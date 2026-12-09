#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <thread>

#include "embedding/EmbeddingGenerator.h"

namespace
{
const std::string kModel = std::string(SSE_SOURCE_DIR) + "/models/model.onnx";
const std::string kVocab = std::string(SSE_SOURCE_DIR) + "/models/vocab.txt";

EmbeddingGenerator* generator()
{
    static std::unique_ptr<EmbeddingGenerator> g = []
    {
        std::unique_ptr<EmbeddingGenerator> e;
        if (!std::filesystem::exists(kModel)) return e; // model not downloaded
        e = std::make_unique<EmbeddingGenerator>();
        EmbeddingOptions o;
        o.batchSize = 4;
        e->load(kModel, kVocab, o);
        return e;
    }();
    return g.get();
}

float dot(const std::vector<float>& a, const std::vector<float>& b)
{
    float s = 0;
    for (size_t i = 0; i < a.size(); ++i) s += a[i] * b[i];
    return s;
}

#define REQUIRE_MODEL()                                                                                                \
    if (!generator()) GTEST_SKIP() << "models/model.onnx missing: run scripts/download_model.sh"
} // namespace

TEST(Embedding, MatchesPythonReferenceImplementation)
{
    REQUIRE_MODEL();
    std::ifstream in(std::string(SSE_TEST_DATA_DIR) + "/embedding_golden.json");
    const auto golden = nlohmann::json::parse(in);
    for (const auto& c : golden.at("cases"))
    {
        const auto ref = c.at("embedding").get<std::vector<float>>();
        const auto got = generator()->embed(c.at("text").get<std::string>());
        ASSERT_EQ(got.size(), ref.size());
        EXPECT_GT(dot(got, ref), 0.9999f) << c.at("text").get<std::string>().substr(0, 60);
        float maxDiff = 0;
        for (size_t i = 0; i < ref.size(); ++i) maxDiff = std::max(maxDiff, std::fabs(got[i] - ref[i]));
        EXPECT_LT(maxDiff, 1e-3f);
    }
}

TEST(Embedding, BatchedEqualsOneByOneDespitePadding)
{
    REQUIRE_MODEL();
    const std::vector<std::string> texts = {
        "short",       "a somewhat longer sentence about databases",
        "x",           "medium length text here",
        "another one", "the longest sentence in this batch talks about many different things"};
    const auto batched = generator()->embedBatch(texts);
    ASSERT_EQ(batched.size(), texts.size());
    for (size_t i = 0; i < texts.size(); ++i)
    {
        const auto single = generator()->embed(texts[i]);
        EXPECT_GT(dot(batched[i], single), 0.99999f) << texts[i];
        EXPECT_NEAR(dot(single, single), 1.0f, 1e-4f); // L2-normalised
    }
}

TEST(Embedding, UsesConfiguredBatchSize)
{
    REQUIRE_MODEL();
    const auto before = generator()->runCalls();
    generator()->embedBatch(std::vector<std::string>(10, "same text")); // batch size 4 -> 3 calls
    EXPECT_EQ(generator()->runCalls() - before, 3u);
    EXPECT_EQ(generator()->dimension(), 384);
}

TEST(Embedding, ConcurrentCallsShareOneSession)
{
    REQUIRE_MODEL();
    const auto expected = generator()->embed("concurrency check sentence");
    std::atomic<int> bad{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 6; ++t)
        threads.emplace_back(
            [&]
            {
                for (int i = 0; i < 5; ++i)
                    if (dot(generator()->embed("concurrency check sentence"), expected) < 0.99999f) ++bad;
            });
    for (auto& th : threads) th.join();
    EXPECT_EQ(bad.load(), 0);
}

TEST(Embedding, SemanticSanity)
{
    REQUIRE_MODEL();
    const auto q = generator()->embed("how to cook pasta");
    const auto related = generator()->embed("boil spaghetti in salted water");
    const auto unrelated = generator()->embed("TCP congestion control algorithms");
    EXPECT_GT(dot(q, related), dot(q, unrelated));
}

// The query-embedding cache keys on the lower-cased, whitespace-collapsed query and
// embeds that form. This is only valid because the model is uncased; verify it.
TEST(Embedding, CaseAndSpacingDoNotChangeTheEmbedding)
{
    REQUIRE_MODEL();
    const auto a = generator()->embed("How Do  Vector DATABASES work?");
    const auto b = generator()->embed("how do vector databases work?");
    ASSERT_EQ(a.size(), b.size());
    for (size_t i = 0; i < a.size(); ++i) EXPECT_FLOAT_EQ(a[i], b[i]);
}
