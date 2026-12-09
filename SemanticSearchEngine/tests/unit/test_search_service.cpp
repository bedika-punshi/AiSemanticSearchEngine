#include <gtest/gtest.h>
#include <unistd.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <set>
#include <thread>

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
    const auto docs =
        SearchService::aggregateByDocument({{1, 0.5f}, {4, 0.7f}, {2, 0.9f}, {3, 0.1f}, {5, 0.99f}}, docOf);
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
        manager =
            std::make_unique<IndexManager>(TestDb::instance().db(), *index, embedder, parser, chunker, registry, mo);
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
    TestDb::instance().db().forEachEmbedding(FakeEmbedder::kDim,
                                             [&](long long id, long long doc, const float*)
                                             {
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

// ---------------------------------------------------------------- hybrid (item 8)

TEST(SearchFusion, ReciprocalRankFusion)
{
    using DS = SearchService::DocScore;
    // doc 1: semantic #1, keyword #3; doc 2: keyword #1 only; doc 3: semantic #2, keyword #2
    const std::vector<DS> sem = {{1, 11, 0.9f}, {3, 31, 0.8f}};
    const std::vector<DS> kw = {{2, 21, 5.f}, {3, 32, 4.f}, {1, 12, 3.f}};
    const auto fused = SearchService::fuseRrf(sem, kw, 60);
    ASSERT_EQ(fused.size(), 3u);
    // 3: 1/62 + 1/62 = 0.03226 ; 1: 1/61 + 1/63 = 0.03227 -> 1 wins by a hair; 2: 1/61
    EXPECT_EQ(fused[0].documentId, 1);
    EXPECT_NEAR(fused[0].score, 1.0 / 61 + 1.0 / 63, 1e-12);
    EXPECT_EQ(fused[1].documentId, 3);
    EXPECT_EQ(fused[2].documentId, 2);
    EXPECT_EQ(fused[2].semanticRank, 0);
    EXPECT_EQ(fused[2].keywordRank, 1);
    EXPECT_EQ(fused[1].semanticChunk, 31);
    EXPECT_EQ(fused[1].keywordChunk, 32);
}

namespace
{
std::vector<long long> docIds(const SearchResponse& r)
{
    std::vector<long long> out;
    for (const auto& h : r.hits) out.push_back(h.document.id);
    return out;
}
} // namespace

TEST_F(SearchServiceTest, PrefilterAndOverfetchAgreeOnFlatIndex)
{
    for (int i = 0; i < 30; ++i)
        write((i % 3 == 0 ? "rare/" : "common/") + std::string("d") + std::to_string(i) + ".txt",
              "Document " + std::to_string(i) + " text number " + std::to_string(i * 7) + ".");
    ASSERT_TRUE(manager->rescan(false, "test").error.empty());

    SearchRequest req;
    req.query = "document text";
    req.mode = SearchMode::Semantic;
    req.filter.category = "rare";
    req.limit = 5;

    SearchOptions pre;
    pre.resultCacheCapacity = 0;
    SearchOptions over = pre;
    over.prefilterMaxSubset = 1; // force the overfetch path
    SearchService a(TestDb::instance().db(), *index, embedder, pre);
    SearchService b(TestDb::instance().db(), *index, embedder, over);
    const auto ra = a.search(req);
    const auto rb = b.search(req);
    EXPECT_NE(ra.strategy.find("prefilter"), std::string::npos) << ra.strategy;
    EXPECT_NE(rb.strategy.find("overfetch"), std::string::npos) << rb.strategy;
    EXPECT_EQ(ra.hits.size(), 5u);
    EXPECT_EQ(docIds(ra), docIds(rb)); // both exact on a Flat index
    EXPECT_EQ(ra.total, 10);           // the prefilter path sees the whole subset
    for (const auto& h : ra.hits) EXPECT_EQ(h.document.category, "rare");
}

TEST_F(SearchServiceTest, KeywordModeUsesFullTextSearchWithStemming)
{
    write("a.txt", "The indexer was indexing thousands of files overnight.");
    write("b.txt", "Bananas are yellow and rich in potassium.");
    write("c.txt", "Completely unrelated prose about the weather.");
    ASSERT_TRUE(manager->rescan(false, "test").error.empty());
    SearchRequest req;
    req.mode = SearchMode::Keyword;
    req.query = "indexes banana"; // stems: index, banana (OR semantics)
    const auto r = service().search(req);
    ASSERT_EQ(r.hits.size(), 2u);
    std::set<std::string> names;
    for (const auto& h : r.hits)
    {
        names.insert(fs::path(h.document.filePath).filename().string());
        EXPECT_GT(h.keywordScore, 0);
        EXPECT_EQ(h.semanticRank, 0);
    }
    EXPECT_EQ(names, (std::set<std::string>{"a.txt", "b.txt"}));
    req.query = "zebra";
    EXPECT_TRUE(service().search(req).hits.empty());
}

TEST_F(SearchServiceTest, HybridFusesBothListsAndKeepsSemanticSnippet)
{
    write("exact.txt", "Kubernetes operators reconcile desired state.");
    write("other1.txt", "Gardening tips for spring tomatoes.");
    write("other2.txt", "A recipe for sourdough bread.");
    ASSERT_TRUE(manager->rescan(false, "test").error.empty());
    SearchRequest req;
    req.query = "Kubernetes operators reconcile desired state."; // exact text: top in both lists
    const auto r = service().search(req);
    ASSERT_FALSE(r.hits.empty());
    EXPECT_EQ(fs::path(r.hits[0].document.filePath).filename(), "exact.txt");
    EXPECT_EQ(r.hits[0].semanticRank, 1);
    EXPECT_EQ(r.hits[0].keywordRank, 1);
    EXPECT_NEAR(r.hits[0].score, 2.0 / 61, 1e-9);
    EXPECT_NEAR(r.hits[0].similarity, 1.0, 1e-5);
    EXPECT_NE(r.strategy.find("hybrid-rrf"), std::string::npos);
    EXPECT_EQ(r.total, 3); // every doc is in the semantic list
    for (size_t i = 1; i < r.hits.size(); ++i) EXPECT_EQ(r.hits[i].keywordRank, 0);
}

TEST_F(SearchServiceTest, FilterOnlyQueriesAreOrderedByRecency)
{
    write("notes/old.txt", "Old note.");
    write("notes/new.txt", "New note.");
    write("misc/x.txt", "Other.");
    const auto now = fs::last_write_time(root / "notes/new.txt");
    fs::last_write_time(root / "notes/old.txt", now - std::chrono::hours(48));
    ASSERT_TRUE(manager->rescan(false, "test").error.empty());

    SearchRequest req;
    req.filter.category = "notes";
    const auto r = service().search(req);
    EXPECT_EQ(r.strategy, "filter-only:recency");
    EXPECT_EQ(r.total, 2);
    ASSERT_EQ(r.hits.size(), 2u);
    EXPECT_EQ(fs::path(r.hits[0].document.filePath).filename(), "new.txt");
    EXPECT_EQ(fs::path(r.hits[1].document.filePath).filename(), "old.txt");
    EXPECT_EQ(r.hits[0].snippet, "New note.");
}

// VectorIndex takes a std::shared_mutex (shared for searches, exclusive for
// add/remove/swap), so searches can run while the writer thread updates it.
TEST_F(SearchServiceTest, SearchesRunSafelyDuringIndexing)
{
    for (int i = 0; i < 40; ++i)
        write("bulk/f" + std::to_string(i) + ".txt", "File " + std::to_string(i) + " about concurrent indexing.");
    SearchService s = service();
    manager->addChangeListener([&](long long) { s.invalidateResults(); });
    std::atomic<bool> done{false};
    std::atomic<int> searches{0}, errors{0};
    std::vector<std::thread> readers;
    for (int t = 0; t < 4; ++t)
        readers.emplace_back(
            [&, t]
            {
                while (!done)
                {
                    try
                    {
                        SearchRequest r;
                        r.query = "concurrent indexing " + std::to_string(t);
                        r.mode = t % 2 ? SearchMode::Semantic : SearchMode::Hybrid;
                        r.useCache = t == 3;
                        for (const auto& h : s.search(r).hits) EXPECT_GT(h.document.id, 0);
                        ++searches;
                    }
                    catch (const std::exception& e)
                    {
                        ++errors;
                        ADD_FAILURE() << e.what();
                    }
                }
            });
    const auto report = manager->rescan(false, "test");
    fs::remove_all(root / "bulk");
    const auto report2 = manager->rescan(false, "test"); // deletions while searching
    done = true;
    for (auto& t : readers) t.join();
    EXPECT_EQ(report.stats.inserted, 40);
    EXPECT_EQ(report2.stats.deleted, 40);
    EXPECT_EQ(errors.load(), 0);
    EXPECT_GT(searches.load(), 0);
    EXPECT_EQ(index->size(), 0);
}
