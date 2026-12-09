#include "indexing/VectorIndex.h"

#include <faiss/IndexFlat.h>
#include <faiss/IndexHNSW.h>
#include <faiss/IndexIDMap.h>
#include <faiss/IndexIVFFlat.h>
#include <faiss/impl/IDSelector.h>
#include <faiss/impl/io.h>
#include <faiss/index_io.h>
#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>

#include "util/Log.h"
#include "util/Sha256.h"

namespace fs = std::filesystem;

namespace
{
constexpr char kMagic[8] = {'S', 'S', 'E', 'V', 'I', 'D', 'X', '\0'};
constexpr uint32_t kFormatVersion = 1;

template <typename T>
void put(std::string& out, T v)
{
    out.append(reinterpret_cast<const char*>(&v), sizeof(T));
}

template <typename T>
T get(const std::string& in, size_t& pos)
{
    if (pos + sizeof(T) > in.size()) throw IndexLoadError("index file truncated");
    T v;
    std::memcpy(&v, in.data() + pos, sizeof(T));
    pos += sizeof(T);
    return v;
}

faiss::IndexIVF* asIvf(faiss::Index* idx) { return dynamic_cast<faiss::IndexIVF*>(idx); }

void fsyncPath(const std::string& path, bool directory)
{
    const int fd = ::open(path.c_str(), directory ? O_RDONLY : O_WRONLY);
    if (fd >= 0)
    {
        ::fsync(fd);
        ::close(fd);
    }
}
} // namespace

IndexType parseIndexType(const std::string& s)
{
    if (s == "flat") return IndexType::Flat;
    if (s == "hnsw") return IndexType::HNSW;
    if (s == "ivf") return IndexType::IVF;
    throw std::invalid_argument("unknown index type '" + s + "' (flat, hnsw, ivf)");
}

std::string toString(IndexType t)
{
    switch (t)
    {
        case IndexType::Flat: return "flat";
        case IndexType::HNSW: return "hnsw";
        case IndexType::IVF: return "ivf";
    }
    return "?";
}

VectorIndex::VectorIndex(const VectorIndexOptions& options) : options_(options)
{
    if (options_.dimension <= 0) throw std::invalid_argument("dimension must be > 0");
    createEmpty();
}

VectorIndex::~VectorIndex() = default;

void VectorIndex::createEmpty()
{
    const int d = options_.dimension;
    switch (options_.type)
    {
        case IndexType::Flat:
        {
            auto* idmap = new faiss::IndexIDMap2(new faiss::IndexFlatIP(d));
            idmap->own_fields = true;
            index_.reset(idmap);
            break;
        }
        case IndexType::HNSW:
        {
            auto* hnsw = new faiss::IndexHNSWFlat(d, options_.hnswM, faiss::METRIC_INNER_PRODUCT);
            hnsw->hnsw.efConstruction = options_.hnswEfConstruction;
            hnsw->hnsw.efSearch = options_.hnswEfSearch;
            auto* idmap = new faiss::IndexIDMap2(hnsw);
            idmap->own_fields = true;
            index_.reset(idmap);
            break;
        }
        case IndexType::IVF:
        {
            // Created untrained with nlist=1; build()/first add() retrains with the real nlist.
            auto* quantizer = new faiss::IndexFlatIP(d);
            auto* ivf = new faiss::IndexIVFFlat(quantizer, d, 1, faiss::METRIC_INNER_PRODUCT);
            ivf->own_fields = true;
            ivf->set_direct_map_type(faiss::DirectMap::Hashtable);
            index_.reset(ivf);
            break;
        }
    }
    chunkToDoc_.clear();
    tombstones_.clear();
    tombstoneSelector_.reset();
    tombstoneBatch_.reset();
}

void VectorIndex::addLocked(const std::vector<long long>& ids, const std::vector<long long>& docIds,
                            const std::vector<float>& vectors)
{
    const size_t n = ids.size();
    if (docIds.size() != n || vectors.size() != n * static_cast<size_t>(options_.dimension))
        throw std::invalid_argument("VectorIndex::add: ids/docIds/vectors size mismatch");
    if (n == 0) return;
    for (long long id : ids)
    {
        if (chunkToDoc_.count(id) || tombstones_.count(id))
            throw std::invalid_argument("VectorIndex::add: duplicate id " + std::to_string(id));
    }

    if (options_.type == IndexType::IVF)
    {
        auto* ivf = asIvf(index_.get());
        if (!ivf->is_trained)
        {
            // Train on the vectors we have; nlist limited so each list gets >= 39 points.
            const size_t nlist =
                std::max<size_t>(1, std::min<size_t>(static_cast<size_t>(options_.ivfNlist), n / 39));
            auto* quantizer = new faiss::IndexFlatIP(options_.dimension);
            auto* fresh = new faiss::IndexIVFFlat(quantizer, options_.dimension, nlist, faiss::METRIC_INNER_PRODUCT);
            fresh->own_fields = true;
            fresh->cp.seed = 1234; // deterministic k-means
            fresh->set_direct_map_type(faiss::DirectMap::Hashtable);
            fresh->train(static_cast<faiss::idx_t>(n), vectors.data());
            fresh->nprobe = std::min<size_t>(static_cast<size_t>(options_.ivfNprobe), nlist);
            index_.reset(fresh);
            LOG_INFO("index", "trained IVF with nlist=" << nlist << " on " << n << " vectors");
        }
    }
    std::vector<faiss::idx_t> fids(ids.begin(), ids.end());
    index_->add_with_ids(static_cast<faiss::idx_t>(n), vectors.data(), fids.data());
    for (size_t i = 0; i < n; ++i) chunkToDoc_[ids[i]] = docIds[i];
}

void VectorIndex::build(const std::vector<long long>& ids, const std::vector<long long>& docIds,
                        const std::vector<float>& vectors)
{
    std::unique_lock<std::shared_mutex> lock(mutex_);
    createEmpty();
    addLocked(ids, docIds, vectors);
}

void VectorIndex::add(const std::vector<long long>& ids, const std::vector<long long>& docIds,
                      const std::vector<float>& vectors)
{
    std::unique_lock<std::shared_mutex> lock(mutex_);
    addLocked(ids, docIds, vectors);
}

void VectorIndex::rebuildTombstoneSelector()
{
    if (tombstones_.empty())
    {
        tombstoneSelector_.reset();
        tombstoneBatch_.reset();
        return;
    }
    std::vector<faiss::idx_t> t(tombstones_.begin(), tombstones_.end());
    tombstoneBatch_ = std::make_unique<faiss::IDSelectorBatch>(t.size(), t.data());
    tombstoneSelector_ = std::make_unique<faiss::IDSelectorNot>(tombstoneBatch_.get());
}

void VectorIndex::remove(const std::vector<long long>& ids)
{
    std::unique_lock<std::shared_mutex> lock(mutex_);
    std::vector<faiss::idx_t> present;
    for (long long id : ids)
    {
        if (chunkToDoc_.erase(id)) present.push_back(id);
    }
    if (present.empty()) return;
    if (options_.type == IndexType::HNSW)
    {
        tombstones_.insert(present.begin(), present.end());
        rebuildTombstoneSelector();
    }
    else if (options_.type == IndexType::IVF)
    {
        // The IVF hashtable direct map only accepts IDSelectorArray.
        faiss::IDSelectorArray sel(present.size(), present.data());
        index_->remove_ids(sel);
    }
    else
    {
        faiss::IDSelectorBatch sel(present.size(), present.data());
        index_->remove_ids(sel);
    }
}

bool VectorIndex::liveLocked(long long id) const { return chunkToDoc_.count(id) > 0; }

std::vector<VectorHit> VectorIndex::search(const float* query, int k) const
{
    std::shared_lock<std::shared_mutex> lock(mutex_);
    const long long live = static_cast<long long>(chunkToDoc_.size());
    if (k <= 0 || live == 0) return {};
    const faiss::idx_t kk = std::min<faiss::idx_t>(k, live);
    std::vector<float> dist(static_cast<size_t>(kk));
    std::vector<faiss::idx_t> labels(static_cast<size_t>(kk), -1);

    if (options_.type == IndexType::HNSW)
    {
        faiss::SearchParametersHNSW p;
        p.efSearch = std::max<int>(options_.hnswEfSearch, static_cast<int>(kk));
        p.sel = tombstoneSelector_.get();
        index_->search(1, query, kk, dist.data(), labels.data(), &p);
    }
    else if (options_.type == IndexType::IVF)
    {
        const auto* ivf = asIvf(index_.get());
        if (!ivf->is_trained) return {};
        faiss::SearchParametersIVF p;
        p.nprobe = std::min<size_t>(static_cast<size_t>(options_.ivfNprobe), ivf->nlist);
        index_->search(1, query, kk, dist.data(), labels.data(), &p);
    }
    else
    {
        index_->search(1, query, kk, dist.data(), labels.data());
    }
    std::vector<VectorHit> hits;
    hits.reserve(static_cast<size_t>(kk));
    for (faiss::idx_t i = 0; i < kk; ++i)
    {
        if (labels[i] < 0 || !liveLocked(labels[i])) continue;
        hits.push_back({labels[i], dist[i]});
    }
    return hits;
}

std::vector<VectorHit> VectorIndex::searchSubset(const float* query, int k, const std::vector<long long>& ids) const
{
    std::shared_lock<std::shared_mutex> lock(mutex_);
    if (k <= 0 || ids.empty()) return {};
    const int d = options_.dimension;
    std::vector<float> buf(static_cast<size_t>(d));
    std::vector<VectorHit> scored;
    scored.reserve(ids.size());
    for (long long id : ids)
    {
        if (!liveLocked(id)) continue;
        index_->reconstruct(id, buf.data()); // external id: IDMap2 rev_map / IVF direct map
        float s = 0;
        for (int i = 0; i < d; ++i) s += buf[static_cast<size_t>(i)] * query[i];
        scored.push_back({id, s});
    }
    const size_t kk = std::min<size_t>(static_cast<size_t>(k), scored.size());
    std::partial_sort(scored.begin(), scored.begin() + static_cast<long>(kk), scored.end(),
                      [](const VectorHit& a, const VectorHit& b) {
                          return a.score > b.score || (a.score == b.score && a.id < b.id);
                      });
    scored.resize(kk);
    return scored;
}

void VectorIndex::setSearchParameters(int hnswEfSearch, int ivfNprobe)
{
    if (hnswEfSearch < 1 || ivfNprobe < 1) throw std::invalid_argument("search parameters must be >= 1");
    std::unique_lock<std::shared_mutex> lock(mutex_);
    options_.hnswEfSearch = hnswEfSearch;
    options_.ivfNprobe = ivfNprobe;
}

long long VectorIndex::size() const
{
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return static_cast<long long>(chunkToDoc_.size());
}

long long VectorIndex::tombstones() const
{
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return static_cast<long long>(tombstones_.size());
}

bool VectorIndex::needsCompaction() const
{
    std::shared_lock<std::shared_mutex> lock(mutex_);
    const auto stored = static_cast<double>(index_->ntotal);
    return stored > 0 && static_cast<double>(tombstones_.size()) / stored > 0.2;
}

long long VectorIndex::documentOf(long long chunkId) const
{
    std::shared_lock<std::shared_mutex> lock(mutex_);
    auto it = chunkToDoc_.find(chunkId);
    return it == chunkToDoc_.end() ? -1 : it->second;
}

std::string VectorIndex::describe() const
{
    std::shared_lock<std::shared_mutex> lock(mutex_);
    std::ostringstream o;
    o << toString(options_.type) << " d=" << options_.dimension << " live=" << chunkToDoc_.size()
      << " stored=" << index_->ntotal;
    if (options_.type == IndexType::HNSW)
        o << " M=" << options_.hnswM << " efSearch=" << options_.hnswEfSearch << " tombstones=" << tombstones_.size();
    if (options_.type == IndexType::IVF)
    {
        const auto* ivf = asIvf(index_.get());
        o << " nlist=" << (ivf ? ivf->nlist : 0) << " nprobe=" << options_.ivfNprobe;
    }
    return o.str();
}

void VectorIndex::swap(VectorIndex& other)
{
    if (this == &other) return;
    std::unique_lock<std::shared_mutex> a(mutex_, std::defer_lock);
    std::unique_lock<std::shared_mutex> b(other.mutex_, std::defer_lock);
    std::lock(a, b);
    std::swap(options_, other.options_);
    std::swap(index_, other.index_);
    std::swap(chunkToDoc_, other.chunkToDoc_);
    std::swap(tombstones_, other.tombstones_);
    std::swap(tombstoneSelector_, other.tombstoneSelector_);
    std::swap(tombstoneBatch_, other.tombstoneBatch_);
}

// ====================================================================== persistence
void VectorIndex::save(const std::string& path, long long generation) const
{
    std::string blob;
    {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        blob.append(kMagic, sizeof(kMagic));
        put<uint32_t>(blob, kFormatVersion);
        put<uint32_t>(blob, static_cast<uint32_t>(options_.type));
        put<uint32_t>(blob, static_cast<uint32_t>(options_.dimension));
        put<uint32_t>(blob, 0);
        put<int64_t>(blob, generation);
        put<uint64_t>(blob, chunkToDoc_.size());
        for (const auto& [chunk, doc] : chunkToDoc_)
        {
            put<int64_t>(blob, chunk);
            put<int64_t>(blob, doc);
        }
        put<uint64_t>(blob, tombstones_.size());
        for (long long t : tombstones_) put<int64_t>(blob, t);
        faiss::VectorIOWriter w;
        faiss::write_index(index_.get(), &w);
        put<uint64_t>(blob, w.data.size());
        blob.append(reinterpret_cast<const char*>(w.data.data()), w.data.size());
    }
    sha256::Hasher h;
    h.update(blob);
    blob += h.finalRaw();

    const fs::path target(path);
    if (target.has_parent_path()) fs::create_directories(target.parent_path());
    const std::string tmp = path + ".tmp." + std::to_string(::getpid());
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) throw std::runtime_error("cannot write " + tmp);
        out.write(blob.data(), static_cast<std::streamsize>(blob.size()));
        out.flush();
        if (!out) throw std::runtime_error("short write to " + tmp);
    }
    fsyncPath(tmp, false);
    std::error_code ec;
    fs::rename(tmp, target, ec);
    if (ec)
    {
        fs::remove(tmp);
        throw std::runtime_error("cannot rename " + tmp + " -> " + path + ": " + ec.message());
    }
    fsyncPath(target.has_parent_path() ? target.parent_path().string() : ".", true);
}

std::unique_ptr<VectorIndex> VectorIndex::load(const std::string& path, const VectorIndexOptions& expected,
                                               long long* generation)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) throw IndexLoadError("index file not found: " + path);
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string data = ss.str();
    if (data.size() < sizeof(kMagic) + 32) throw IndexLoadError("index file truncated");
    if (std::memcmp(data.data(), kMagic, sizeof(kMagic)) != 0) throw IndexLoadError("not an index file (bad magic)");

    const std::string body = data.substr(0, data.size() - 32);
    sha256::Hasher h;
    h.update(body);
    if (h.finalRaw() != data.substr(data.size() - 32)) throw IndexLoadError("index checksum mismatch (corrupt file)");

    size_t pos = sizeof(kMagic);
    if (get<uint32_t>(body, pos) != kFormatVersion) throw IndexLoadError("unsupported index format version");
    const auto type = static_cast<IndexType>(get<uint32_t>(body, pos));
    const auto dim = static_cast<int>(get<uint32_t>(body, pos));
    get<uint32_t>(body, pos);
    const long long gen = get<int64_t>(body, pos);
    if (type != expected.type)
        throw IndexLoadError("index type changed (file: " + toString(type) + ", config: " + toString(expected.type) + ")");
    if (dim != expected.dimension) throw IndexLoadError("embedding dimension changed");

    auto vi = std::make_unique<VectorIndex>(expected);
    const auto nMap = get<uint64_t>(body, pos);
    vi->chunkToDoc_.reserve(nMap);
    for (uint64_t i = 0; i < nMap; ++i)
    {
        const long long chunk = get<int64_t>(body, pos);
        vi->chunkToDoc_[chunk] = get<int64_t>(body, pos);
    }
    const auto nTomb = get<uint64_t>(body, pos);
    for (uint64_t i = 0; i < nTomb; ++i) vi->tombstones_.insert(get<int64_t>(body, pos));
    const auto faissLen = get<uint64_t>(body, pos);
    if (pos + faissLen != body.size()) throw IndexLoadError("index file has wrong length");
    faiss::VectorIOReader r;
    r.data.assign(reinterpret_cast<const uint8_t*>(body.data() + pos),
                  reinterpret_cast<const uint8_t*>(body.data() + pos + faissLen));
    try
    {
        vi->index_.reset(faiss::read_index(&r));
    }
    catch (const std::exception& e)
    {
        throw IndexLoadError(std::string("FAISS could not read index: ") + e.what());
    }
    if (static_cast<size_t>(vi->index_->ntotal) != vi->chunkToDoc_.size() + vi->tombstones_.size())
        throw IndexLoadError("index vector count does not match its id map");
    if (auto* hnsw = dynamic_cast<faiss::IndexHNSW*>(dynamic_cast<faiss::IndexIDMap2*>(vi->index_.get())
                                                         ? dynamic_cast<faiss::IndexIDMap2*>(vi->index_.get())->index
                                                         : nullptr))
        hnsw->hnsw.efSearch = expected.hnswEfSearch;
    vi->rebuildTombstoneSelector();
    if (generation) *generation = gen;
    return vi;
}
