// Trie autocomplete and request metrics.
#include <gtest/gtest.h>

#include <atomic>
#include <thread>

#include "TestDb.h"
#include "metrics/Metrics.h"
#include "search/Autocomplete.h"
#include "trie/Trie.h"

TEST(Trie, CompletesByWeightUnderPrefix)
{
    Trie t;
    t.insert("vector", "vector", 5);
    t.insert("vectors", "vectors", 2);
    t.insert("vertex", "vertex", 9);
    t.insert("index", "index", 100);
    t.insert("vector", "vector", 1); // weights add up -> 6
    t.build();
    auto s = t.complete("ve", 10);
    ASSERT_EQ(s.size(), 3u);
    EXPECT_EQ(s[0].text, "vertex");
    EXPECT_EQ(s[1].text, "vector");
    EXPECT_DOUBLE_EQ(s[1].weight, 6);
    EXPECT_EQ(s[2].text, "vectors");
    EXPECT_EQ(t.complete("vec", 1).size(), 1u);
    EXPECT_TRUE(t.complete("x", 5).empty());
    EXPECT_EQ(t.complete("", 1)[0].text, "index");
    EXPECT_EQ(t.size(), 4u);
}

TEST(Trie, KeepsOnlyTopKPerNodeButAllEntriesReachable)
{
    Trie t;
    for (int i = 0; i < 100; ++i) t.insert("w" + std::to_string(i), "w" + std::to_string(i), i);
    t.build();
    auto s = t.complete("w", 100);
    ASSERT_EQ(s.size(), Trie::kTopK);
    EXPECT_EQ(s[0].text, "w99");
    // A more specific prefix still finds low-weight entries.
    EXPECT_EQ(t.complete("w3", 1)[0].text, "w39");
    EXPECT_EQ(t.complete("w0", 1)[0].text, "w0");
}

TEST(Autocomplete, TermExtraction)
{
    EXPECT_EQ(Autocomplete::terms("The FAISS index, and 2024 vectors: ok!"),
              (std::vector<std::string>{"faiss", "index", "vectors"}));
}

TEST(Autocomplete, BuildsFromTitlesAndChunkTermsAndRebuildsWhenStale)
{
    REQUIRE_DB();
    TestDb::instance().truncateAll();
    Database& db = TestDb::instance().db();
    auto insert = [&](const std::string& path, const std::string& title, const std::string& text)
    {
        UpsertOp op;
        op.path = path;
        op.size = 1;
        op.mtimeNs = 1;
        op.contentHash = std::string(64, path.back());
        op.meta.title = title;
        op.meta.fileType = "txt";
        op.chunks.push_back(ChunkData{0, text, 3, std::vector<float>(4, 0.5f)});
        db.applyBatch({op});
    };
    insert("/a", "Kubernetes Operators Guide", "kubernetes clusters run containers");
    insert("/b", "Other", "kubernetes scheduling of pods");
    Autocomplete ac(db);
    auto s = ac.suggest("kub", 5);
    ASSERT_GE(s.size(), 2u);
    EXPECT_EQ(s[0].text, "Kubernetes Operators Guide"); // titles first
    EXPECT_EQ(s[1].text, "kubernetes");
    EXPECT_DOUBLE_EQ(s[1].weight, 2); // in two chunks
    EXPECT_TRUE(ac.suggest("pods", 5).size() == 1);

    insert("/c", "Podman Notes", "podman containers");
    EXPECT_TRUE(ac.suggest("podm", 5).empty()); // not marked stale: still the old trie
    ac.markStale();
    EXPECT_EQ(ac.suggest("podm", 5)[0].text, "Podman Notes");
}

TEST(Autocomplete, ConcurrentReadersDuringRebuilds)
{
    REQUIRE_DB();
    Autocomplete ac(TestDb::instance().db());
    std::atomic<bool> stop{false};
    std::atomic<long long> served{0};
    std::vector<std::thread> readers;
    for (int i = 0; i < 4; ++i)
        readers.emplace_back(
            [&]
            {
                while (!stop)
                {
                    ac.suggest("k", 5);
                    ++served;
                }
            });
    for (int i = 0; i < 20; ++i)
    {
        ac.markStale();
        ac.rebuild();
    }
    stop = true;
    for (auto& t : readers) t.join();
    EXPECT_GT(served.load(), 0);
}

TEST(Metrics, NearestRankPercentiles)
{
    std::vector<double> v;
    for (int i = 1; i <= 100; ++i) v.push_back(i);
    EXPECT_DOUBLE_EQ(Metrics::percentile(v, 0.50), 50);
    EXPECT_DOUBLE_EQ(Metrics::percentile(v, 0.95), 95);
    EXPECT_DOUBLE_EQ(Metrics::percentile(v, 0.99), 99);
    EXPECT_DOUBLE_EQ(Metrics::percentile({7}, 0.99), 7);
    EXPECT_DOUBLE_EQ(Metrics::percentile({}, 0.5), 0);
}

TEST(Metrics, RecordsPerRouteWithSlidingWindow)
{
    Metrics m(4);
    for (int i = 1; i <= 6; ++i) m.record("GET /search", 200, i); // window keeps 3,4,5,6
    m.record("GET /search", 503, 100);                            // window: 4,5,6,100
    const auto s = m.summary();
    ASSERT_EQ(s.size(), 1u);
    EXPECT_EQ(s[0].count, 7u);
    EXPECT_EQ(s[0].errors, 1u);
    EXPECT_DOUBLE_EQ(s[0].sumMs, 121);
    EXPECT_EQ(s[0].windowSize, 4u);
    EXPECT_DOUBLE_EQ(s[0].p50, 5);
    EXPECT_DOUBLE_EQ(s[0].p99, 100);
    EXPECT_EQ(s[0].byStatus.at(200), 6u);
    const std::string prom = m.prometheus({{"sse_vectors", 3}});
    EXPECT_NE(prom.find("sse_http_request_duration_ms{route=\"GET /search\",quantile=\"0.95\"} 100"),
              std::string::npos);
    EXPECT_NE(prom.find("sse_http_requests_total{route=\"GET /search\",status=\"503\"} 1"), std::string::npos);
    EXPECT_NE(prom.find("sse_vectors 3"), std::string::npos);
}

TEST(Metrics, RouteLabelsCollapseIds)
{
    EXPECT_EQ(Metrics::routeLabel("DELETE", "/documents/42"), "DELETE /documents/{id}");
    EXPECT_EQ(Metrics::routeLabel("GET", "/"), "GET /");
    EXPECT_EQ(Metrics::routeLabel("GET", "/search"), "GET /search");
}
