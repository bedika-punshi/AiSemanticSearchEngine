// Incremental indexing: scanner, planner, IndexManager (scan/upload/delete/
// persistence/coalescing) and the file watcher.
#include <gtest/gtest.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <thread>

#include "FakeEmbedder.h"
#include "TestDb.h"
#include "chunking/Chunker.h"
#include "indexing/IndexManager.h"
#include "indexing/IndexStore.h"
#include "indexing/Scanner.h"
#include "monitor/FileWatcher.h"
#include "parser/DocumentParser.h"
#include "parser/ParserRegistry.h"

namespace fs = std::filesystem;

namespace
{
fs::path makeTempDir(const std::string& tag)
{
    const fs::path p = fs::temp_directory_path() / ("sse_" + tag + "_" + std::to_string(::getpid()));
    fs::remove_all(p);
    fs::create_directories(p);
    return fs::path(normalizePath(p.string()));
}

void writeFile(const fs::path& p, const std::string& content)
{
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << content;
}

std::string text(const std::string& topic, int n = 5)
{
    std::string s;
    for (int i = 0; i < n; ++i) s += "Line " + std::to_string(i) + " discusses " + topic + " in some detail. ";
    return s;
}
} // namespace

// ---------------------------------------------------------------- scanner

TEST(Scanner, ListsSupportedFilesAndSkipsHiddenSidecarsAndExcluded)
{
    const fs::path root = makeTempDir("scan");
    writeFile(root / "a.txt", "a");
    writeFile(root / "sub/b.md", "b");
    writeFile(root / "sub/b.md.meta.json", "{}");
    writeFile(root / ".hidden.txt", "h");
    writeFile(root / ".git/config.txt", "g");
    writeFile(root / "index/vectors.txt", "x");
    writeFile(root / "image.png", "p");
    const ParserRegistry reg = ParserRegistry::withDefaults();
    const ScanResult r = scanDirectory(root.string(), reg, {(root / "index").string()});
    std::set<std::string> names;
    for (const auto& f : r.files) names.insert(fs::path(f.path).lexically_relative(root).string());
    EXPECT_EQ(names, (std::set<std::string>{"a.txt", "sub/b.md"}));
    EXPECT_EQ(r.unsupported, 1);
    EXPECT_TRUE(r.errors.empty());
    for (const auto& f : r.files) EXPECT_TRUE(fs::path(f.path).is_absolute());
    EXPECT_THROW(scanDirectory((root / "missing").string(), reg), std::runtime_error);
    fs::remove_all(root);
}

TEST(Scanner, SidecarEditBumpsEffectiveMtime)
{
    const fs::path root = makeTempDir("sidecar");
    writeFile(root / "a.txt", "a");
    const ParserRegistry reg = ParserRegistry::withDefaults();
    const long long before = scanDirectory(root.string(), reg).files.at(0).mtimeNs;
    writeFile(root / "a.txt.meta.json", "{\"author\":\"x\"}");
    fs::last_write_time(root / "a.txt.meta.json", fs::last_write_time(root / "a.txt") + std::chrono::seconds(3));
    EXPECT_GT(scanDirectory(root.string(), reg).files.at(0).mtimeNs, before);
    fs::remove_all(root);
}

TEST(Planner, ClassifiesNewChangedUnchangedDeletedExcluded)
{
    const std::vector<ScannedFile> files = {
        {"/d/new.txt", 10, 100}, {"/d/same.txt", 20, 200}, {"/d/touched.txt", 30, 301}, {"/d/excluded.txt", 1, 1}};
    const std::unordered_map<std::string, FileState> known = {
        {"/d/same.txt", {1, 20, 200, "h1"}}, {"/d/touched.txt", {2, 30, 300, "h2"}}, {"/d/gone.txt", {3, 5, 5, "h3"}}};
    const std::unordered_set<std::string> excluded = {"/d/excluded.txt"};

    IndexPlan p = planIncremental(files, known, excluded, false, true);
    ASSERT_EQ(p.tasks.size(), 2u);
    EXPECT_EQ(p.tasks[0].path, "/d/new.txt");
    EXPECT_FALSE(p.tasks[0].previous);
    EXPECT_EQ(p.tasks[1].path, "/d/touched.txt");
    ASSERT_TRUE(p.tasks[1].previous);
    EXPECT_EQ(p.tasks[1].previous->contentHash, "h2");
    EXPECT_EQ(p.unchanged, 1);
    EXPECT_EQ(p.excluded, 1);
    EXPECT_EQ(p.deletions, (std::vector<std::string>{"/d/gone.txt"}));

    // full: unchanged files are re-verified (by hash, in the worker)
    p = planIncremental(files, known, excluded, true, true);
    EXPECT_EQ(p.tasks.size(), 3u);
    EXPECT_EQ(p.unchanged, 0);

    // a scan with errors must not delete what it could not see
    p = planIncremental(files, known, excluded, false, false);
    EXPECT_TRUE(p.deletions.empty());
}

// ---------------------------------------------------------------- IndexManager

class IndexManagerTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        REQUIRE_DB();
        TestDb::instance().truncateAll();
        root = makeTempDir("mgr");
        indexFile = (fs::temp_directory_path() / ("sse_mgr_index_" + std::to_string(::getpid()) + ".faiss")).string();
        fs::remove(indexFile);
        opts.dimension = FakeEmbedder::kDim;
        index = std::make_unique<VectorIndex>(opts);
        IndexManagerOptions mo;
        mo.documentsRoot = root.string();
        mo.indexPath = indexFile;
        mo.workers = 3;
        mo.queueCapacity = 4;
        mo.dbBatchSize = 4;
        manager = std::make_unique<IndexManager>(db(), *index, embedder, parser, chunker, registry, mo);
    }
    void TearDown() override
    {
        manager.reset();
        fs::remove_all(root);
        fs::remove(indexFile);
    }
    Database& db() { return TestDb::instance().db(); }

    fs::path root;
    std::string indexFile;
    FakeEmbedder embedder;
    ParserRegistry registry = ParserRegistry::withDefaults();
    DocumentParser parser{registry};
    Chunker chunker{testTokenizer(), 40, 10};
    VectorIndexOptions opts;
    std::unique_ptr<VectorIndex> index;
    std::unique_ptr<IndexManager> manager;
};

TEST_F(IndexManagerTest, RescanIsIncrementalAndPersistsIndex)
{
    writeFile(root / "a/one.txt", text("one"));
    writeFile(root / "b/two.md", "# Two\n\n" + text("two"));
    std::atomic<int> notifications{0};
    manager->addChangeListener([&](long long) { ++notifications; });

    IndexRunReport r = manager->rescan(false, "test");
    EXPECT_TRUE(r.error.empty()) << r.error;
    EXPECT_EQ(r.scanned, 2);
    EXPECT_EQ(r.stats.inserted, 2);
    EXPECT_GT(notifications.load(), 0);
    ASSERT_TRUE(fs::exists(indexFile));

    // The saved file is in sync with PostgreSQL, so it loads without a rebuild.
    IndexLoadReport load;
    auto loaded = loadOrRebuild(indexFile, opts, db(), &load);
    EXPECT_FALSE(load.rebuilt) << load.reason;
    EXPECT_EQ(loaded->size(), index->size());

    r = manager->rescan(false, "test");
    EXPECT_EQ(r.unchanged, 2);
    EXPECT_EQ(r.stats.queued, 0);

    fs::remove(root / "a/one.txt");
    r = manager->rescan(false, "test");
    EXPECT_EQ(r.stats.deleted, 1);
    EXPECT_EQ(db().documentCount(), 1);
    EXPECT_EQ(index->size(), db().chunkCount());

    // Full rescan re-hashes but does not re-embed unchanged content.
    const int calls = embedder.calls.load();
    r = manager->rescan(true, "test");
    EXPECT_EQ(r.stats.touched, 1);
    EXPECT_EQ(embedder.calls.load(), calls);
    EXPECT_EQ(manager->status().runs, 4);
}

TEST_F(IndexManagerTest, DeleteExcludesUntilUploadedAgain)
{
    writeFile(root / "keep.txt", text("keep"));
    writeFile(root / "drop.txt", text("drop"));
    manager->rescan(false, "test");
    const auto id = db().documentIdForPath((root / "drop.txt").string());
    ASSERT_TRUE(id);

    auto deleted = manager->deleteDocument(*id);
    ASSERT_TRUE(deleted);
    EXPECT_FALSE(deleted->chunkIds.empty());
    EXPECT_EQ(index->size(), db().chunkCount());
    for (long long c : deleted->chunkIds) EXPECT_EQ(index->documentOf(c), -1);
    EXPECT_FALSE(manager->deleteDocument(*id)); // already gone

    // The file is still on disk but scans leave it out.
    IndexRunReport r = manager->rescan(false, "test");
    EXPECT_EQ(r.excluded, 1);
    EXPECT_EQ(db().documentCount(), 1);

    // An explicit (upload) index of that path brings it back.
    r = manager->indexFiles({(root / "drop.txt").string()}, "upload");
    EXPECT_EQ(r.stats.inserted, 1);
    EXPECT_EQ(db().documentCount(), 2);
    EXPECT_EQ(manager->rescan(false, "test").excluded, 0);
}

TEST_F(IndexManagerTest, StaleOrCorruptIndexFileIsRebuiltFromDatabase)
{
    writeFile(root / "a.txt", text("alpha"));
    manager->rescan(false, "test");
    const long long vectors = index->size();

    // Corrupt the file: loading must detect it and rebuild from the chunks table.
    {
        std::fstream f(indexFile, std::ios::in | std::ios::out | std::ios::binary);
        f.seekp(-8, std::ios::end);
        f.write("garbage!", 8);
    }
    IndexLoadReport load;
    auto rebuilt = loadOrRebuild(indexFile, opts, db(), &load);
    EXPECT_TRUE(load.rebuilt);
    EXPECT_EQ(rebuilt->size(), vectors);

    // Stale: database changed after the file was written.
    writeFile(root / "b.txt", text("beta"));
    auto stale = std::make_unique<VectorIndex>(opts);
    IndexManagerOptions mo;
    mo.documentsRoot = root.string();
    mo.indexPath = (fs::path(indexFile).string() + ".other");
    IndexManager other(db(), *stale, embedder, parser, chunker, registry, mo);
    other.indexFiles({(root / "b.txt").string()}, "test");
    load = {};
    rebuilt = loadOrRebuild(indexFile, opts, db(), &load);
    EXPECT_TRUE(load.rebuilt);
    EXPECT_NE(load.reason.find("stale"), std::string::npos) << load.reason;
    EXPECT_EQ(rebuilt->size(), db().chunkCount());
    fs::remove(mo.indexPath);
}

TEST_F(IndexManagerTest, BackgroundRequestsAreCoalesced)
{
    writeFile(root / "a.txt", text("alpha"));
    manager->startBackground();
    // Many requests in a burst become at most a couple of runs, not one per request.
    int fresh = 0;
    for (int i = 0; i < 50; ++i) fresh += manager->requestRescan(false, "burst") ? 1 : 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline)
    {
        const auto s = manager->status();
        if (!s.running && !s.queued && s.runs > 0) break;
        std::this_thread::yield();
    }
    const auto s = manager->status();
    EXPECT_GE(s.runs, 1);
    EXPECT_EQ(s.runs, fresh); // one run per request that was not merged
    EXPECT_LT(s.runs, 50);    // a 50-request burst cannot finish 50 scans
    EXPECT_EQ(db().documentCount(), 1);
    manager->stopBackground();
}

// ---------------------------------------------------------------- watcher

namespace
{
struct Signal
{
    std::mutex m;
    std::condition_variable cv;
    int count = 0;
    void fire()
    {
        {
            std::lock_guard<std::mutex> l(m);
            ++count;
        }
        cv.notify_all();
    }
    bool waitFor(int target, std::chrono::milliseconds timeout)
    {
        std::unique_lock<std::mutex> l(m);
        return cv.wait_for(l, timeout, [&] { return count >= target; });
    }
};

void watcherRoundTrip(FileWatcher::Mode mode)
{
    const fs::path root = makeTempDir("watch");
    writeFile(root / "existing.txt", "x");
    const ParserRegistry reg = ParserRegistry::withDefaults();
    Signal sig;
    FileWatcher w(root.string(), reg, mode, 50, {}, [&] { sig.fire(); });
    w.start();
    writeFile(root / "new.txt", "created"); // create
    EXPECT_TRUE(sig.waitFor(1, std::chrono::seconds(5))) << w.activeMode();
    writeFile(root / "sub/nested.md", "# nested"); // new sub-directory
    EXPECT_TRUE(sig.waitFor(2, std::chrono::seconds(5))) << w.activeMode();
    fs::remove(root / "existing.txt"); // delete
    EXPECT_TRUE(sig.waitFor(3, std::chrono::seconds(5))) << w.activeMode();
    w.stop();
    EXPECT_EQ(w.activeMode(), "off");
    fs::remove_all(root);
}
} // namespace

TEST(FileWatcher, PollingDetectsCreateNestedAndDelete) { watcherRoundTrip(FileWatcher::Mode::Poll); }

TEST(FileWatcher, InotifyDetectsCreateNestedAndDelete)
{
    if (!FileWatcher::inotifyAvailable()) GTEST_SKIP() << "inotify is Linux-only";
    watcherRoundTrip(FileWatcher::Mode::Inotify);
}

TEST(FileWatcher, ParseMode)
{
    EXPECT_EQ(FileWatcher::parseMode("POLL"), FileWatcher::Mode::Poll);
    EXPECT_EQ(FileWatcher::parseMode("off"), FileWatcher::Mode::Off);
    EXPECT_THROW(FileWatcher::parseMode("sometimes"), std::invalid_argument);
}

TEST_F(IndexManagerTest, FailedFilesAreRetriedOnlyWhenChanged)
{
    writeFile(root / "bad.pdf", "not a pdf");
    IndexRunReport r = manager->rescan(false, "test");
    EXPECT_EQ(r.stats.failed, 1);
    r = manager->rescan(false, "test");
    EXPECT_EQ(r.stats.failed, 0);
    EXPECT_EQ(r.knownFailures, 1);
    r = manager->rescan(true, "test"); // full rescans retry everything
    EXPECT_EQ(r.stats.failed, 1);
    writeFile(root / "bad.pdf", "still not a pdf, but different");
    r = manager->rescan(false, "test");
    EXPECT_EQ(r.stats.failed, 1);
    fs::remove(root / "bad.pdf");
    writeFile(root / "bad.pdf", "%"); // re-created with other content
    EXPECT_EQ(manager->rescan(false, "test").stats.failed, 1);
}

TEST_F(IndexManagerTest, DuplicatesAreNotRecheckedUntilChanged)
{
    writeFile(root / "a.txt", text("same"));
    writeFile(root / "b.txt", text("same"));
    IndexRunReport r = manager->rescan(false, "test");
    EXPECT_EQ(r.stats.inserted, 1);
    EXPECT_EQ(r.stats.duplicates, 1);
    r = manager->rescan(false, "test");
    EXPECT_EQ(r.stats.queued, 0);
    EXPECT_EQ(r.knownFailures, 1);
    // Once the original is deleted, the next (incremental) scan indexes the former
    // duplicate in the same run that removes the original.
    const std::string dupName = db().documentIdForPath((root / "a.txt").string()) ? "b.txt" : "a.txt";
    const std::string keptName = dupName == "b.txt" ? "a.txt" : "b.txt";
    fs::remove(root / keptName);
    r = manager->rescan(false, "test");
    EXPECT_EQ(r.stats.deleted, 1);
    EXPECT_EQ(r.stats.inserted, 1);
    EXPECT_EQ(r.stats.duplicates, 0);
    EXPECT_TRUE(db().documentIdForPath((root / dupName).string()));
}
