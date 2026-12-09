#include <gtest/gtest.h>
#include <unistd.h>

#include <filesystem>
#include <fstream>

#include "FakeEmbedder.h"
#include "TestDb.h"
#include "chunking/Chunker.h"
#include "indexing/IndexManager.h"
#include "indexing/Scanner.h"
#include "parser/DocumentParser.h"
#include "parser/ParserRegistry.h"
#include "search/SearchService.h"

namespace fs = std::filesystem;

TEST(SearchAggregation, BestChunkPerDocumentInScoreOrder)
{
    // chunk id -> document: 1,2,3 -> doc 10; 4 -> doc 20; 5 -> unknown
    auto docOf = [](long long c) -> long long { return c <= 3 ? 10 : (c == 4 ? 20 : -1); };
    const auto docs = SearchService::aggregateByDocument({{1, 0.5f}, {4, 0.7f}, {2, 0.9f}, {3, 0.1f}, {5, 0.99f}},
                                                         docOf);
    ASSERT_EQ(docs.size(), 2u);
    EXPECT_EQ(docs[0].documentId, 10);
    EXPECT_EQ(docs[0].chunkId, 2); // best chunk wins and becomes the snippet
    EXPECT_FLOAT_EQ(docs[0].score, 0.9f);
    EXPECT_EQ(docs[1].documentId, 20);
}

TEST(SearchMode, Parse)
{
    EXPECT_EQ(parseSearchMode("Hybrid"), SearchMode::Hybrid);
    EXPECT_EQ(parseSearchMode("keyword"), SearchMode::Keyword);
    EXPECT_THROW(parseSearchMode("fuzzy"), std::invalid_argument);
}

class SearchServiceTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        REQUIRE_DB();
        TestDb::instance().truncateAll();
        root = fs::temp_directory_path() / ("sse_search_" + std::to_string(::getpid()));
        fs::remove_all(root);
        VectorIndexOptions o;
        o.dimension = FakeEmbedder::kDim;
        index = std::make_unique<VectorIndex>(o);
        IndexManagerOptions mo;
        mo.documentsRoot = root.string();
        mo.indexPath = (root / "idx.faiss").string();
        mo.excludeDirs = {};
        manager = std::make_unique<IndexManager>(TestDb::instance().db(), *index, embedder, parser, chunker,
                                                 registry, mo);
    }
    void TearDown() override
    {
        manager.reset();
        fs::remove_all(root);
    }
    void write(const std::string& rel, const std::string& content)
    {
        fs::create_directories((root / rel).parent_path());
        std::ofstream(root / rel) << content;
    }
    SearchService service() { return SearchService(TestDb::instance().db(), *index, embedder); }

    fs::path root;
    FakeEmbedder embedder;
    ParserRegistry registry = ParserRegistry::withDefaults();
    DocumentParser parser{registry};
    Chunker chunker{testTokenizer(), 200, 50};
    std::unique_ptr<VectorIndex> index;
    std::unique_ptr<IndexManager> manager;
};

TEST_F(SearchServiceTest, ReturnsDocumentsWithBestChunkAsSnippet)
{
    // ~60 sentences exceed the 200-token chunk budget, so this document has several chunks.
    std::string longDoc;
    for (int i = 0; i < 60; ++i) longDoc += "Filler sentence number " + std::to_string(i) + " about nothing much. ";
    write("guides/long.txt", longDoc);
    write("guides/short.txt", "A short note.");
    write("misc/other.txt", "Another unrelated short note.");
    ASSERT_TRUE(manager->rescan(false, "test").error.empty());
    ASSERT_GT(TestDb::instance().db().chunkCount(), 3);

    // The fake embedder maps identical text to identical vectors, so querying with the
    // exact text of a chunk finds that chunk with similarity 1.
    const auto states = TestDb::instance().db().loadFileStates();
    const long long longId = states.at(normalizePath((root / "guides/long.txt").string())).documentId;
    std::vector<long long> ids;
    TestDb::instance().db().forEachEmbedding(FakeEmbedder::kDim, [&](long long id, long long doc, const float*) {
        if (doc == longId) ids.push_back(id);
    });
    ASSERT_GE(ids.size(), 2u);
    const auto chunks = TestDb::instance().db().getChunks({ids[1]});
    const std::string secondChunk = chunks.at(ids[1]).content;

    SearchRequest req;
    req.query = secondChunk;
    req.limit = 10;
    const SearchResponse res = service().search(req);
    ASSERT_FALSE(res.hits.empty());
    EXPECT_EQ(res.hits[0].document.id, longId);
    EXPECT_EQ(res.hits[0].chunkId, ids[1]);
    EXPECT_EQ(res.hits[0].chunkIndex, 1);
    EXPECT_NEAR(res.hits[0].similarity, 1.0, 1e-5);
    EXPECT_EQ(res.hits[0].snippet.substr(0, 40), secondChunk.substr(0, 40));
    EXPECT_EQ(res.total, 3); // one result per document, not per chunk
    std::set<long long> seen;
    for (const auto& h : res.hits) EXPECT_TRUE(seen.insert(h.document.id).second) << "duplicate document";
}

TEST_F(SearchServiceTest, FiltersAndPagination)
{
    write("guides/a.txt", "Alpha guide text.");
    write("guides/b.txt", "Beta guide text.");
    write("misc/c.txt", "Gamma misc text.");
    ASSERT_TRUE(manager->rescan(false, "test").error.empty());
    SearchService s = service();

    SearchRequest req;
    req.query = "guide";
    req.filter.category = "guides";
    SearchResponse res = s.search(req);
    EXPECT_EQ(res.total, 2);
    for (const auto& h : res.hits) EXPECT_EQ(h.document.category, "guides");

    req.filter.category = "nope";
    EXPECT_TRUE(s.search(req).hits.empty());

    req.filter = {};
    req.limit = 2;
    const auto page1 = s.search(req);
    req.offset = 2;
    const auto page2 = s.search(req);
    ASSERT_EQ(page1.hits.size(), 2u);
    ASSERT_EQ(page2.hits.size(), 1u);
    for (const auto& h : page1.hits) EXPECT_NE(h.document.id, page2.hits[0].document.id);

    req.limit = 0;
    EXPECT_THROW(s.search(req), std::invalid_argument);
}

TEST_F(SearchServiceTest, ResultCacheHitsAndIsInvalidatedByIndexChanges)
{
    write("a.txt", "Alpha text about caching.");
    ASSERT_TRUE(manager->rescan(false, "test").error.empty());
    SearchService s = service();
    manager->addChangeListener([&](long long) { s.invalidateResults(); });

    SearchRequest req;
    req.query = "caching";
    EXPECT_FALSE(s.search(req).cached);
    req.query = "  CACHING "; // same normalized key
    const auto again = s.search(req);
    EXPECT_TRUE(again.cached);
    EXPECT_EQ(again.hits.size(), 1u);

    req.useCache = false; // bypass
    EXPECT_FALSE(s.search(req).cached);
    req.useCache = true;

    // Query embedding was computed once for the three searches.
    EXPECT_EQ(s.embeddingCacheStats().misses, 1u);

    // New document -> listener clears results -> fresh result includes it.
    write("b.txt", "Beta text about caching too.");
    ASSERT_EQ(manager->rescan(false, "test").stats.inserted, 1);
    const auto fresh = s.search(req);
    EXPECT_FALSE(fresh.cached);
    EXPECT_EQ(fresh.hits.size(), 2u);
    EXPECT_GE(s.resultCacheStats().invalidations, 1u);
    EXPECT_EQ(s.resultCacheStats().hits, 1u);
}

TEST(SearchCacheKey, NormalizesQueryAndIncludesFiltersAndPage)
{
    SearchRequest a, b;
    a.query = "Hello   World";
    b.query = " hello world ";
    EXPECT_EQ(SearchService::cacheKey(a), SearchService::cacheKey(b));
    b.filter.author = "x";
    EXPECT_NE(SearchService::cacheKey(a), SearchService::cacheKey(b));
    b.filter = {};
    b.offset = 10;
    EXPECT_NE(SearchService::cacheKey(a), SearchService::cacheKey(b));
    b.offset = 0;
    b.mode = SearchMode::Keyword;
    EXPECT_NE(SearchService::cacheKey(a), SearchService::cacheKey(b));
}
