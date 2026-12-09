#include <gtest/gtest.h>

#include <cmath>
#include <random>

#include "TestDb.h"
#include "indexing/RecallBenchmark.h"

namespace
{
std::vector<float> unit(std::mt19937& rng, int d)
{
    std::normal_distribution<float> nd;
    std::vector<float> v(static_cast<size_t>(d));
    float n = 0;
    for (auto& x : v)
    {
        x = nd(rng);
        n += x * x;
    }
    for (auto& x : v) x /= std::sqrt(n);
    return v;
}
} // namespace

TEST(RecallBenchmark, FlatIsExactAndSweepIsMonotoneEnough)
{
    REQUIRE_DB();
    TestDb::instance().truncateAll();
    Database& db = TestDb::instance().db();
    constexpr int kDim = 16;
    std::mt19937 rng(7);
    std::vector<WriteOp> ops;
    for (int doc = 0; doc < 200; ++doc)
    {
        UpsertOp op;
        op.path = "/r/" + std::to_string(doc);
        op.size = 1;
        op.mtimeNs = 1;
        op.contentHash = std::string(60, 'a') + std::to_string(1000 + doc);
        op.meta.title = op.path;
        op.meta.fileType = "txt";
        for (int c = 0; c < 5; ++c) op.chunks.push_back(ChunkData{c, "t", 1, unit(rng, kDim)});
        ops.push_back(std::move(op));
    }
    db.applyBatch(ops);

    std::vector<std::vector<float>> queries;
    for (int i = 0; i < 50; ++i) queries.push_back(unit(rng, kDim));
    VectorIndexOptions base;
    base.dimension = kDim;
    base.hnswM = 8;
    base.ivfNlist = 16;
    RecallSweep sweep;
    sweep.hnswEfSearch = {10, 200};
    sweep.ivfNprobe = {1, 16};
    const auto points = measureRecall(db, base, queries, 10, sweep);
    ASSERT_EQ(points.size(), 5u);
    EXPECT_EQ(points[0].index, "flat");
    EXPECT_DOUBLE_EQ(points[0].recall, 1.0);
    EXPECT_EQ(points[0].vectors, 1000);
    EXPECT_EQ(points[1].index, "hnsw");
    EXPECT_GE(points[2].recall, points[1].recall); // larger efSearch is not worse
    EXPECT_GT(points[2].recall, 0.95);
    EXPECT_EQ(points[3].index, "ivf");
    EXPECT_DOUBLE_EQ(points[4].recall, 1.0); // nprobe == nlist scans every list: exact
    EXPECT_LT(points[3].recall, 1.0);         // nprobe 1 of 16 misses neighbours
}
