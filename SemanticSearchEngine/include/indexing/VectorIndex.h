#pragma once

#include <memory>
#include <shared_mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace faiss
{
struct Index;
struct IDSelector;
} // namespace faiss

enum class IndexType
{
    Flat,
    HNSW,
    IVF
};

IndexType parseIndexType(const std::string& s); // "flat" | "hnsw" | "ivf"
std::string toString(IndexType t);

struct VectorIndexOptions
{
    IndexType type = IndexType::Flat;
    int dimension = 384;
    int hnswM = 32;
    int hnswEfConstruction = 200;
    int hnswEfSearch = 64;
    int ivfNlist = 64;
    int ivfNprobe = 8;
};

struct VectorHit
{
    long long id = 0; // chunk id
    float score = 0;  // inner product == cosine similarity for normalised vectors
};

class IndexLoadError : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

// FAISS vector index whose vector ids are the PostgreSQL chunk ids.
//
//  Flat: IndexIDMap2(IndexFlatIP)                 exact; remove_ids supported
//  HNSW: IndexIDMap2(IndexHNSWFlat, inner product) HNSW cannot delete, so removed
//        ids are tombstoned and filtered at search time; compact when needed
//  IVF:  IndexIVFFlat with native ids + hashtable direct map (IndexIDMap must not
//        wrap IVF: its remove_ids assumes the sub-index renumbers ids)
//
// Thread safety: a std::shared_mutex guards everything. Searches take a shared
// lock and run concurrently; add/remove/swap take an exclusive lock (FAISS add is
// not thread-safe).
class VectorIndex
{
public:
    explicit VectorIndex(const VectorIndexOptions& options);
    ~VectorIndex();

    // Replaces the contents with these vectors (row-major ids.size() x dimension).
    // IVF is trained on them.
    void build(const std::vector<long long>& ids, const std::vector<long long>& docIds,
               const std::vector<float>& vectors);

    void add(const std::vector<long long>& ids, const std::vector<long long>& docIds,
             const std::vector<float>& vectors);
    void remove(const std::vector<long long>& ids);

    // Top-k over all live vectors.
    std::vector<VectorHit> search(const float* query, int k) const;

    // Exact top-k restricted to `ids` (pre-filtering): vectors are reconstructed
    // from the index and scored directly, so recall is 100% for every index type.
    std::vector<VectorHit> searchSubset(const float* query, int k, const std::vector<long long>& ids) const;

    long long size() const;                        // live vectors
    long long tombstones() const;                  // HNSW only
    bool needsCompaction() const;                  // tombstones > 20% of stored vectors
    long long documentOf(long long chunkId) const; // -1 if unknown
    const VectorIndexOptions& options() const { return options_; }
    std::string describe() const;

    // Changes search-time parameters (HNSW efSearch, IVF nprobe) without rebuilding.
    void setSearchParameters(int hnswEfSearch, int ivfNprobe);

    // Atomic save: header (magic, version, type, dimension, generation) + id maps +
    // tombstones + FAISS blob + SHA-256 checksum, written to a temp file, fsynced,
    // then renamed over `path`.
    void save(const std::string& path, long long generation) const;

    // Throws IndexLoadError if the file is missing, truncated, has a bad checksum,
    // wrong version, or does not match `expected` (type/dimension).
    static std::unique_ptr<VectorIndex> load(const std::string& path, const VectorIndexOptions& expected,
                                             long long* generation);

    // Exchanges contents with another index (used to publish a rebuilt index).
    void swap(VectorIndex& other);

private:
    void createEmpty();
    void addLocked(const std::vector<long long>& ids, const std::vector<long long>& docIds,
                   const std::vector<float>& vectors);
    void rebuildTombstoneSelector();
    bool liveLocked(long long id) const;

    VectorIndexOptions options_;
    std::unique_ptr<faiss::Index> index_;
    std::unordered_map<long long, long long> chunkToDoc_; // live ids only
    std::unordered_set<long long> tombstones_;            // HNSW
    std::unique_ptr<faiss::IDSelector> tombstoneSelector_;
    std::unique_ptr<faiss::IDSelector> tombstoneBatch_;
    mutable std::shared_mutex mutex_;
};
