#include <gtest/gtest.h>

#include "TestDb.h"
#include "util/Sha256.h"

namespace
{
UpsertOp makeDoc(const std::string& path, const std::string& content, const std::string& author = "Unknown",
                 const std::string& category = "General", std::vector<std::string> tags = {},
                 const std::string& type = "txt", long long mtime = 1700000000000000000LL)
{
    UpsertOp op;
    op.path = path;
    op.size = static_cast<long long>(content.size());
    op.mtimeNs = mtime;
    op.contentHash = sha256::hex(content);
    op.meta.title = path;
    op.meta.fileType = type;
    op.meta.author = author;
    op.meta.category = category;
    op.meta.tags = std::move(tags);
    ChunkData c;
    c.index = 0;
    c.text = content;
    c.tokenCount = 3;
    c.embedding = {0.5f, -0.25f, 1.0f};
    op.chunks.push_back(c);
    return op;
}

class DatabaseTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        REQUIRE_DB();
        TestDb::instance().truncateAll();
    }
    Database& db() { return TestDb::instance().db(); }
};
} // namespace

TEST(Sha256, KnownVectors)
{
    EXPECT_EQ(sha256::hex(""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    EXPECT_EQ(sha256::hex("abc"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    sha256::Hasher h;
    h.update("a");
    h.update("bc");
    EXPECT_EQ(h.finalHex(), sha256::hex("abc"));
}

TEST(EmbeddingCodec, RoundTrip)
{
    const std::vector<float> v = {1.5f, -2.0f, 0.0f, 3.25e-7f};
    EXPECT_EQ(Database::decodeEmbedding(Database::encodeEmbedding(v)), v);
}

TEST_F(DatabaseTest, MigrationsAreIdempotent)
{
    EXPECT_TRUE(db().migrate(std::string(SSE_SOURCE_DIR) + "/sql/migrations").empty());
}

TEST_F(DatabaseTest, InsertUpdateTouchDeleteLifecycle)
{
    const long long g0 = db().generation();
    auto r1 = db().applyBatch({makeDoc("/docs/a.txt", "alpha content")});
    ASSERT_EQ(r1.results.size(), 1u);
    EXPECT_EQ(r1.results[0].outcome, OpResult::Outcome::Inserted);
    ASSERT_EQ(r1.results[0].newChunkIds.size(), 1u);
    EXPECT_EQ(r1.generation, g0 + 1);
    const long long docId = r1.results[0].documentId;
    const long long chunkId = r1.results[0].newChunkIds[0];

    auto states = db().loadFileStates();
    ASSERT_TRUE(states.count("/docs/a.txt"));
    EXPECT_EQ(states["/docs/a.txt"].documentId, docId);
    EXPECT_EQ(states["/docs/a.txt"].contentHash, sha256::hex("alpha content"));

    // update replaces chunks: old ids reported for removal, new ids differ
    auto r2 = db().applyBatch({makeDoc("/docs/a.txt", "alpha content v2")});
    EXPECT_EQ(r2.results[0].outcome, OpResult::Outcome::Updated);
    EXPECT_EQ(r2.results[0].documentId, docId);
    EXPECT_EQ(r2.results[0].removedChunkIds, std::vector<long long>{chunkId});
    EXPECT_NE(r2.results[0].newChunkIds[0], chunkId);
    EXPECT_EQ(db().chunkCount(), 1);

    TouchOp t;
    t.path = "/docs/a.txt";
    t.size = 99;
    t.mtimeNs = 1800000000000000000LL;
    t.meta.title = "Renamed";
    t.meta.author = "Bob";
    t.meta.category = "Cat";
    t.meta.tags = {"X", "x", " y "};
    auto r3 = db().applyBatch({t});
    EXPECT_EQ(r3.results[0].outcome, OpResult::Outcome::Touched);
    EXPECT_EQ(r3.generation, r2.generation) << "touch does not change vectors";
    auto doc = db().getDocument(docId);
    ASSERT_TRUE(doc);
    EXPECT_EQ(doc->fileSize, 99);
    EXPECT_EQ(doc->author, "Bob");
    EXPECT_EQ(doc->tags, (std::vector<std::string>{"x", "y"}));
    EXPECT_EQ(doc->modifiedAt, "2027-01-15T08:00:00Z");

    auto r4 = db().applyBatch({DeleteOp{"/docs/a.txt"}, DeleteOp{"/docs/missing.txt"}});
    EXPECT_EQ(r4.results[0].outcome, OpResult::Outcome::Deleted);
    EXPECT_EQ(r4.results[0].removedChunkIds.size(), 1u);
    EXPECT_EQ(r4.results[1].outcome, OpResult::Outcome::Missing);
    EXPECT_EQ(db().documentCount(), 0);
    EXPECT_EQ(db().chunkCount(), 0) << "chunks cascade-deleted";
}

TEST_F(DatabaseTest, DuplicateContentIsSkipped)
{
    auto r = db().applyBatch({makeDoc("/a.txt", "same"), makeDoc("/b.txt", "same"), makeDoc("/c.txt", "other")});
    EXPECT_EQ(r.results[0].outcome, OpResult::Outcome::Inserted);
    EXPECT_EQ(r.results[1].outcome, OpResult::Outcome::Duplicate);
    EXPECT_EQ(r.results[1].duplicateOf, "/a.txt");
    EXPECT_EQ(r.results[2].outcome, OpResult::Outcome::Inserted);
    // across batches too
    auto r2 = db().applyBatch({makeDoc("/d.txt", "other")});
    EXPECT_EQ(r2.results[0].outcome, OpResult::Outcome::Duplicate);
    EXPECT_EQ(db().pathWithHash(sha256::hex("same"), "/zzz"), std::optional<std::string>("/a.txt"));
    EXPECT_FALSE(db().pathWithHash(sha256::hex("same"), "/a.txt"));
    // an indexed file changed into a duplicate: its old version is removed
    auto r3 = db().applyBatch({makeDoc("/c.txt", "same")});
    EXPECT_EQ(r3.results[0].outcome, OpResult::Outcome::Duplicate);
    EXPECT_EQ(r3.results[0].removedChunkIds.size(), 1u);
    EXPECT_EQ(db().documentCount(), 1);
}

TEST_F(DatabaseTest, CopyEscapingAndEmbeddingsRoundTrip)
{
    const std::string tricky = "tab\there\nnewline \\ backslash \r cr \xC3\xA9\xE4\xBD\xA0 'quote' \"dq\" \\N";
    auto op = makeDoc("/t.txt", tricky);
    op.chunks[0].embedding = {0.125f, -7.5f, 3.0f};
    auto r = db().applyBatch({op});
    const long long cid = r.results[0].newChunkIds[0];
    auto chunks = db().getChunks({cid});
    ASSERT_EQ(chunks.size(), 1u);
    EXPECT_EQ(chunks[cid].content, tricky);
    int seen = 0;
    db().forEachEmbedding(3,
                          [&](long long id, long long doc, const float* v)
                          {
                              EXPECT_EQ(id, cid);
                              EXPECT_EQ(doc, r.results[0].documentId);
                              EXPECT_EQ(v[0], 0.125f);
                              EXPECT_EQ(v[1], -7.5f);
                              ++seen;
                          });
    EXPECT_EQ(seen, 1);
    EXPECT_THROW(db().forEachEmbedding(4, [](long long, long long, const float*) {}), std::runtime_error);
}

TEST_F(DatabaseTest, MetadataFiltersAreParameterisedAndCaseInsensitive)
{
    db().applyBatch({makeDoc("/1.txt", "one", "Alice", "Web", {"seo", "html"}, "txt"),
                     makeDoc("/2.md", "two", "bob", "Web", {"css"}, "md"),
                     makeDoc("/3.txt", "three", "Alice", "Unix", {"bash"}, "txt")});
    MetadataFilter f;
    f.author = "ALICE";
    EXPECT_EQ(db().filteredDocumentIds(f).size(), 2u);
    f.category = "web";
    EXPECT_EQ(db().filteredDocumentIds(f).size(), 1u);
    MetadataFilter tag;
    tag.tag = "SEO";
    EXPECT_EQ(db().filteredChunkIds(tag).size(), 1u);
    MetadataFilter type;
    type.fileType = ".MD";
    EXPECT_EQ(db().countFilteredChunks(type), 1);
    MetadataFilter evil;
    evil.author = "x' OR '1'='1";
    EXPECT_EQ(db().filteredDocumentIds(evil).size(), 0u);
    EXPECT_EQ(db().countFilteredChunks(MetadataFilter{}), 3);
}

TEST_F(DatabaseTest, KeywordSearchUsesOrSemanticsAndFilters)
{
    db().applyBatch({makeDoc("/n.txt", "Configure nginx as a reverse proxy server", "A", "Web"),
                     makeDoc("/p.txt", "PostgreSQL indexes speed up queries", "B", "Db"),
                     makeDoc("/x.txt", "nothing relevant at all", "C", "Misc")});
    auto hits = db().keywordSearch("how do I configure a proxy with postgres indexes?", MetadataFilter{}, 10);
    ASSERT_EQ(hits.size(), 2u); // OR semantics: both partial matches
    for (const auto& h : hits) EXPECT_GT(h.rank, 0.0f);
    MetadataFilter f;
    f.category = "db";
    hits = db().keywordSearch("configure proxy postgresql", f, 10);
    ASSERT_EQ(hits.size(), 1u);
    EXPECT_TRUE(db().keywordSearch("the and of", MetadataFilter{}, 10).empty()) << "stop words only";
}

TEST_F(DatabaseTest, ListDocumentsByRecencyWithPagination)
{
    db().applyBatch({makeDoc("/old.txt", "a", "X", "C", {}, "txt", 1000000000000000000LL),
                     makeDoc("/new.txt", "b", "X", "C", {}, "txt", 1700000000000000000LL),
                     makeDoc("/mid.txt", "c", "X", "C", {}, "txt", 1500000000000000000LL)});
    long long total = 0;
    auto page = db().listDocuments(MetadataFilter{}, 2, 0, &total);
    EXPECT_EQ(total, 3);
    ASSERT_EQ(page.size(), 2u);
    EXPECT_EQ(page[0].filePath, "/new.txt");
    EXPECT_EQ(page[1].filePath, "/mid.txt");
    page = db().listDocuments(MetadataFilter{}, 2, 2, &total);
    ASSERT_EQ(page.size(), 1u);
    EXPECT_EQ(page[0].filePath, "/old.txt");
    page = db().listDocuments(MetadataFilter{}, 2, 10, &total);
    EXPECT_TRUE(page.empty());
    EXPECT_EQ(total, 3);
}

TEST_F(DatabaseTest, DeleteDocumentExcludesPath)
{
    auto r = db().applyBatch({makeDoc("/gone.txt", "bye")});
    const long long g = r.generation;
    auto d = db().deleteDocument(r.results[0].documentId);
    ASSERT_TRUE(d);
    EXPECT_EQ(d->path, "/gone.txt");
    EXPECT_EQ(d->chunkIds, r.results[0].newChunkIds);
    EXPECT_EQ(d->generation, g + 1);
    EXPECT_TRUE(db().loadExcludedPaths().count("/gone.txt"));
    EXPECT_FALSE(db().deleteDocument(r.results[0].documentId));
    db().unexcludePath("/gone.txt");
    EXPECT_TRUE(db().loadExcludedPaths().empty());
}

TEST_F(DatabaseTest, SearchHistory)
{
    db().saveSearch("first", 3, 12.5);
    db().saveSearch("second", 5, 7.0);
    long long total = 0;
    auto h = db().history(1, 0, &total);
    EXPECT_EQ(total, 2);
    ASSERT_EQ(h.size(), 1u);
    EXPECT_EQ(h[0].query, "second");
    auto stats = db().searchStats();
    EXPECT_EQ(stats.first, 2);
    EXPECT_DOUBLE_EQ(stats.second, 4.0);
}

TEST(DatabaseMigration, LegacyDocumentsTableIsPreservedNotDropped)
{
    REQUIRE_DB();
    const Config& cfg = TestDb::instance().config();
    const std::string name = "sse_test_legacy_" + std::to_string(::getpid());
    pg::Pool admin(pg::ConnectionSpec{cfg.dbHost, cfg.dbPort, "postgres", cfg.dbUser, cfg.dbPassword}, 1);
    {
        auto c = admin.acquire();
        c->exec("DROP DATABASE IF EXISTS " + name + " WITH (FORCE)");
        c->exec("CREATE DATABASE " + name);
    }
    {
        Database legacy(pg::ConnectionSpec{cfg.dbHost, cfg.dbPort, name, cfg.dbUser, cfg.dbPassword}, 1);
        {
            auto c = legacy.pool().acquire();
            c->exec("CREATE TABLE documents (id SERIAL PRIMARY KEY, document_id INTEGER UNIQUE, title TEXT)");
            c->exec("INSERT INTO documents (document_id, title) VALUES (7, 'old row')");
        }
        const auto applied = legacy.migrate(std::string(SSE_SOURCE_DIR) + "/sql/migrations");
        ASSERT_GE(applied.size(), 1u);
        EXPECT_EQ(applied.front(), "001_initial_schema.sql");
        EXPECT_TRUE(legacy.migrate(std::string(SSE_SOURCE_DIR) + "/sql/migrations").empty()); // idempotent
        auto c = legacy.pool().acquire();
        EXPECT_EQ(c->exec("SELECT title FROM documents_legacy").str(0, 0), "old row");
        EXPECT_EQ(c->exec("SELECT count(*) FROM documents").i64(0, 0), 0);
    }
    auto c = admin.acquire();
    c->exec("DROP DATABASE IF EXISTS " + name + " WITH (FORCE)");
}
