#include <gtest/gtest.h>

#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <random>
#include <thread>

#include "indexing/VectorIndex.h"

namespace fs = std::filesystem;

namespace
{
constexpr int kDim = 32;

std::vector<float> randomUnitVectors(size_t n, unsigned seed)
{
    std::mt19937 rng(seed);
    std::normal_distribution<float> nd;
    std::vector<float> v(n * kDim);
    for (size_t i = 0; i < n; ++i)
    {
        float norm = 0;
        for (int d = 0; d < kDim; ++d)
        {
            v[i * kDim + d] = nd(rng);
            norm += v[i * kDim + d] * v[i * kDim + d];
        }
        norm = std::sqrt(norm);
        for (int d = 0; d < kDim; ++d) v[i * kDim + d] /= norm;
    }
    return v;
}

std::vector<long long> ids(size_t n, long long base = 1000)
{
    std::vector<long long> out(n);
    for (size_t i = 0; i < n; ++i) out[i] = base + static_cast<long long>(i) * 3; // sparse, not 0..n-1
    return out;
}

VectorIndexOptions opts(IndexType t)
{
    VectorIndexOptions o;
    o.type = t;
    o.dimension = kDim;
    o.hnswM = 16;
    o.hnswEfSearch = 64;
    o.ivfNlist = 16;
    o.ivfNprobe = 8;
    return o;
}

std::string tempPath(const std::string& name)
{
    return (fs::temp_directory_path() / ("sse_test_" + std::to_string(::getpid()) + "_" + name)).string();
}

class VectorIndexAllTypes : public ::testing::TestWithParam<IndexType>
{
};
} // namespace

TEST_P(VectorIndexAllTypes, BuildSearchRemoveAndSubset)
{
    const size_t n = 1500;
    const auto vecs = randomUnitVectors(n, 7);
    const auto chunkIds = ids(n);
    std::vector<long long> docIds(n);
    for (size_t i = 0; i < n; ++i) docIds[i] = static_cast<long long>(i / 3);

    VectorIndex index(opts(GetParam()));
    index.build(chunkIds, docIds, vecs);
    EXPECT_EQ(index.size(), static_cast<long long>(n));
    EXPECT_EQ(index.documentOf(chunkIds[10]), docIds[10]);
    EXPECT_EQ(index.documentOf(-5), -1);

    // A stored vector is its own nearest neighbour (inner product == 1).
    auto hits = index.search(&vecs[42 * kDim], 5);
    ASSERT_FALSE(hits.empty());
    EXPECT_EQ(hits[0].id, chunkIds[42]);
    EXPECT_NEAR(hits[0].score, 1.0f, 1e-4f);

    // Removal: never returned again; ids map directly to chunk ids.
    index.remove({chunkIds[42], chunkIds[43], 999999});
    EXPECT_EQ(index.size(), static_cast<long long>(n - 2));
    for (const auto& h : index.search(&vecs[42 * kDim], 20)) EXPECT_NE(h.id, chunkIds[42]);
    EXPECT_EQ(index.documentOf(chunkIds[42]), -1);

    // Exact subset search == brute force over the subset.
    std::vector<long long> subset = {chunkIds[1], chunkIds[42], chunkIds[100], chunkIds[200], chunkIds[300]};
    auto sub = index.searchSubset(&vecs[100 * kDim], 3, subset);
    ASSERT_EQ(sub.size(), 3u);
    EXPECT_EQ(sub[0].id, chunkIds[100]);
    for (const auto& h : sub) EXPECT_NE(h.id, chunkIds[42]) << "removed id excluded";
    for (size_t i = 1; i < sub.size(); ++i) EXPECT_GE(sub[i - 1].score, sub[i].score);

    // Incremental add after build.
    const auto more = randomUnitVectors(10, 99);
    index.add(ids(10, 5000000), std::vector<long long>(10, 77), more);
    auto h2 = index.search(&more[3 * kDim], 1);
    ASSERT_EQ(h2.size(), 1u);
    EXPECT_EQ(h2[0].id, 5000000 + 9);
    EXPECT_THROW(index.add({5000000}, {1}, std::vector<float>(kDim, 0.1f)), std::invalid_argument);
}

TEST_P(VectorIndexAllTypes, SaveLoadRoundTripAndCorruptionDetection)
{
    const size_t n = 800;
    const auto vecs = randomUnitVectors(n, 11);
    const auto chunkIds = ids(n);
    VectorIndex index(opts(GetParam()));
    index.build(chunkIds, std::vector<long long>(n, 1), vecs);
    index.remove({chunkIds[5]});
    const std::string path = tempPath(toString(GetParam()) + ".idx");
    index.save(path, 42);
    for (const auto& e : fs::directory_iterator(fs::path(path).parent_path()))
        EXPECT_EQ(e.path().string().find(path + ".tmp"), std::string::npos) << "temp file left behind";

    long long gen = 0;
    auto loaded = VectorIndex::load(path, opts(GetParam()), &gen);
    EXPECT_EQ(gen, 42);
    EXPECT_EQ(loaded->size(), index.size());
    const auto a = index.search(&vecs[77 * kDim], 10);
    const auto b = loaded->search(&vecs[77 * kDim], 10);
    ASSERT_EQ(a.size(), b.size());
    for (size_t i = 0; i < a.size(); ++i) EXPECT_EQ(a[i].id, b[i].id);
    for (const auto& h : loaded->search(&vecs[5 * kDim], 10)) EXPECT_NE(h.id, chunkIds[5]);

    // Wrong type in config -> rejected (caller rebuilds).
    VectorIndexOptions other = opts(GetParam() == IndexType::Flat ? IndexType::HNSW : IndexType::Flat);
    EXPECT_THROW(VectorIndex::load(path, other, &gen), IndexLoadError);

    // Flip one byte in the middle -> checksum mismatch.
    std::string bytes;
    {
        std::ifstream in(path, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), {});
    }
    std::string corrupt = bytes;
    corrupt[corrupt.size() / 2] ^= 0x5A;
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << corrupt;
    }
    EXPECT_THROW(VectorIndex::load(path, opts(GetParam()), &gen), IndexLoadError);
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << bytes.substr(0, bytes.size() / 3);
    }
    EXPECT_THROW(VectorIndex::load(path, opts(GetParam()), &gen), IndexLoadError);
    fs::remove(path);
    EXPECT_THROW(VectorIndex::load(path, opts(GetParam()), &gen), IndexLoadError);
}

INSTANTIATE_TEST_SUITE_P(Types, VectorIndexAllTypes,
                         ::testing::Values(IndexType::Flat, IndexType::HNSW, IndexType::IVF),
                         [](const auto& info) { return toString(info.param); });

TEST(VectorIndex, AnnRecallAgainstFlatIsHigh)
{
    const size_t n = 3000;
    const auto vecs = randomUnitVectors(n, 3);
    const auto chunkIds = ids(n);
    const std::vector<long long> docIds(n, 1);
    VectorIndex flat(opts(IndexType::Flat)), hnsw(opts(IndexType::HNSW)), ivf(opts(IndexType::IVF));
    flat.build(chunkIds, docIds, vecs);
    hnsw.build(chunkIds, docIds, vecs);
    ivf.build(chunkIds, docIds, vecs);
    const auto queries = randomUnitVectors(50, 1234);
    double recallH = 0, recallI = 0;
    for (int q = 0; q < 50; ++q)
    {
        auto truth = flat.search(&queries[q * kDim], 10);
        std::set<long long> t;
        for (auto& h : truth) t.insert(h.id);
        for (auto& h : hnsw.search(&queries[q * kDim], 10)) recallH += t.count(h.id);
        for (auto& h : ivf.search(&queries[q * kDim], 10)) recallI += t.count(h.id);
    }
    recallH /= 500.0;
    recallI /= 500.0;
    EXPECT_GT(recallH, 0.85) << "HNSW recall@10 on random data";
    EXPECT_GT(recallI, 0.50) << "IVF recall@10 on random data (nprobe=8/16)";
}

TEST(VectorIndex, HnswTombstonesAndCompactionFlag)
{
    const auto vecs = randomUnitVectors(100, 5);
    const auto chunkIds = ids(100);
    VectorIndex index(opts(IndexType::HNSW));
    index.build(chunkIds, std::vector<long long>(100, 1), vecs);
    EXPECT_FALSE(index.needsCompaction());
    std::vector<long long> drop(chunkIds.begin(), chunkIds.begin() + 25);
    index.remove(drop);
    EXPECT_EQ(index.tombstones(), 25);
    EXPECT_TRUE(index.needsCompaction());
    for (const auto& h : index.search(&vecs[0], 100)) EXPECT_GE(h.id, chunkIds[25]);
}

TEST(VectorIndex, SearchesRunConcurrentlyWithWrites)
{
    VectorIndex index(opts(IndexType::Flat));
    const auto base = randomUnitVectors(500, 21);
    index.build(ids(500), std::vector<long long>(500, 1), base);
    std::atomic<bool> stop{false};
    std::atomic<long> searches{0};
    std::vector<std::thread> readers;
    for (int t = 0; t < 4; ++t)
        readers.emplace_back(
            [&]
            {
                while (!stop)
                {
                    auto h = index.search(&base[0], 5);
                    if (!h.empty()) ++searches;
                }
            });
    for (int round = 0; round < 50; ++round)
    {
        const auto v = randomUnitVectors(5, 1000 + round);
        auto newIds = ids(5, 10000000 + round * 100);
        index.add(newIds, std::vector<long long>(5, 2), v);
        index.remove({newIds[0]});
    }
    stop = true;
    for (auto& r : readers) r.join();
    EXPECT_GT(searches.load(), 0);
    EXPECT_EQ(index.size(), 500 + 50 * 4);
}

// ---------------------------------------------------------------- rebuild from PostgreSQL
#include "TestDb.h"
#include "indexing/IndexStore.h"
#include "util/Sha256.h"

TEST(IndexStore, MissingStaleOrCorruptIndexIsRebuiltFromPostgres)
{
    REQUIRE_DB();
    auto& tdb = TestDb::instance();
    tdb.truncateAll();
    Database& db = tdb.db();
    std::vector<WriteOp> ops;
    const auto vecs = randomUnitVectors(30, 8);
    for (int i = 0; i < 30; ++i)
    {
        UpsertOp op;
        op.path = "/r/" + std::to_string(i);
        op.contentHash = sha256::hex(op.path);
        op.meta.title = op.path;
        op.meta.fileType = "txt";
        ChunkData c;
        c.text = "chunk " + std::to_string(i);
        c.tokenCount = 2;
        c.embedding.assign(vecs.begin() + i * kDim, vecs.begin() + (i + 1) * kDim);
        op.chunks.push_back(c);
        ops.push_back(op);
    }
    auto batch = db.applyBatch(ops);
    const std::string path = tempPath("store.idx");
    fs::remove(path);
    auto o = opts(IndexType::Flat);

    IndexLoadReport rep;
    auto idx = loadOrRebuild(path, o, db, &rep); // missing -> rebuild
    EXPECT_TRUE(rep.rebuilt);
    EXPECT_EQ(idx->size(), 30);
    auto hit = idx->search(&vecs[4 * kDim], 1);
    ASSERT_EQ(hit.size(), 1u);
    EXPECT_EQ(hit[0].id, batch.results[4].newChunkIds[0]) << "vector id == chunk id";
    EXPECT_EQ(idx->documentOf(hit[0].id), batch.results[4].documentId);

    idx = loadOrRebuild(path, o, db, &rep); // valid -> loaded
    EXPECT_FALSE(rep.rebuilt);

    db.applyBatch({DeleteOp{"/r/0"}}); // generation moves on -> stale
    idx = loadOrRebuild(path, o, db, &rep);
    EXPECT_TRUE(rep.rebuilt);
    EXPECT_NE(rep.reason.find("stale"), std::string::npos);
    EXPECT_EQ(idx->size(), 29);

    o.type = IndexType::HNSW; // config switched to another index type -> rebuild
    idx = loadOrRebuild(path, o, db, &rep);
    EXPECT_TRUE(rep.rebuilt);
    EXPECT_EQ(idx->options().type, IndexType::HNSW);

    {
        std::fstream f(path, std::ios::in | std::ios::out | std::ios::binary);
        f.seekp(40);
        f.put('\x7f');
    }
    idx = loadOrRebuild(path, o, db, &rep); // corrupt -> rebuild
    EXPECT_TRUE(rep.rebuilt);
    EXPECT_NE(rep.reason.find("checksum"), std::string::npos);
    fs::remove(path);
}
