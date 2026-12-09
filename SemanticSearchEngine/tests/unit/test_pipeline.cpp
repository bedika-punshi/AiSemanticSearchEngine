#include <gtest/gtest.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <set>
#include <thread>

#include "TestDb.h"
#include "chunking/Chunker.h"
#include "embedding/IEmbedder.h"
#include "indexing/IndexingPipeline.h"
#include "indexing/VectorIndex.h"
#include "parser/DocumentParser.h"
#include "parser/ParserRegistry.h"
#include "util/BoundedQueue.h"
#include "utils/Tokenizer.h"

namespace fs = std::filesystem;

// ---------------------------------------------------------------- BoundedQueue

TEST(BoundedQueue, FifoAndClose)
{
    BoundedQueue<int> q(4);
    EXPECT_TRUE(q.push(1));
    EXPECT_TRUE(q.push(2));
    EXPECT_EQ(*q.pop(), 1);
    q.close();
    EXPECT_FALSE(q.push(3));
    EXPECT_EQ(*q.pop(), 2); // drains after close
    EXPECT_FALSE(q.pop().has_value());
    EXPECT_TRUE(q.closedAndEmpty());
}

TEST(BoundedQueue, PopForTimesOut)
{
    BoundedQueue<int> q(1);
    EXPECT_FALSE(q.popFor(std::chrono::milliseconds(5)).has_value());
    EXPECT_FALSE(q.closedAndEmpty());
}

TEST(BoundedQueue, ZeroCapacityRejected) { EXPECT_THROW(BoundedQueue<int>(0), std::invalid_argument); }

TEST(BoundedQueue, CloseWakesBlockedProducer)
{
    BoundedQueue<int> q(1);
    ASSERT_TRUE(q.push(1));
    std::atomic<int> result{-1};
    std::thread t([&] { result = q.push(2) ? 1 : 0; }); // blocks: full
    q.close();
    t.join();
    EXPECT_EQ(result.load(), 0);
}

TEST(BoundedQueue, ManyProducersManyConsumers)
{
    BoundedQueue<int> q(8);
    constexpr int kProducers = 4, kConsumers = 4, kPerProducer = 5000;
    std::atomic<long long> sum{0};
    std::atomic<int> count{0};
    std::vector<std::thread> consumers, producers;
    for (int c = 0; c < kConsumers; ++c)
        consumers.emplace_back([&] {
            while (auto v = q.pop())
            {
                sum += *v;
                ++count;
            }
        });
    for (int p = 0; p < kProducers; ++p)
        producers.emplace_back([&, p] {
            for (int i = 0; i < kPerProducer; ++i) q.push(p * kPerProducer + i);
        });
    for (auto& t : producers) t.join();
    q.close();
    for (auto& t : consumers) t.join();
    const long long n = kProducers * kPerProducer;
    EXPECT_EQ(count.load(), n);
    EXPECT_EQ(sum.load(), n * (n - 1) / 2);
}

// ---------------------------------------------------------------- pipeline

namespace
{
constexpr int kDim = 8;

// Deterministic, thread-safe stand-in for the ONNX model: hashes the text into
// a unit vector. Counts calls so tests can prove unchanged files are not re-embedded.
class FakeEmbedder : public IEmbedder
{
public:
    int dimension() const override { return kDim; }
    std::vector<std::vector<float>> embedBatch(const std::vector<std::string>& texts) const override
    {
        ++calls;
        texts_ += static_cast<long long>(texts.size());
        std::vector<std::vector<float>> out;
        for (const auto& t : texts)
        {
            std::vector<float> v(kDim, 0.f);
            const size_t h = std::hash<std::string>{}(t);
            for (int d = 0; d < kDim; ++d) v[d] = static_cast<float>((h >> (d * 7)) & 0x7f) + 1.f;
            float n = 0;
            for (float x : v) n += x * x;
            for (float& x : v) x /= std::sqrt(n);
            out.push_back(std::move(v));
        }
        return out;
    }
    mutable std::atomic<int> calls{0};
    mutable std::atomic<long long> texts_{0};
};

const Tokenizer& tok()
{
    static Tokenizer t = [] {
        Tokenizer tk;
        if (!tk.loadVocab(std::string(SSE_SOURCE_DIR) + "/models/vocab.txt")) throw std::runtime_error("vocab");
        return tk;
    }();
    return t;
}

long long mtimeNs(const fs::path& p)
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(fs::last_write_time(p).time_since_epoch()).count();
}

class PipelineTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        REQUIRE_DB();
        TestDb::instance().truncateAll();
        root = fs::temp_directory_path() / ("sse_pipe_" + std::to_string(::getpid()));
        fs::remove_all(root);
        fs::create_directories(root / "notes");
        VectorIndexOptions o;
        o.dimension = kDim;
        index = std::make_unique<VectorIndex>(o);
    }
    void TearDown() override { fs::remove_all(root); }

    void write(const std::string& rel, const std::string& content)
    {
        fs::create_directories((root / rel).parent_path());
        std::ofstream(root / rel, std::ios::binary) << content;
    }

    // Full scan producer like the real one: new/changed files plus deletions.
    PipelineStats runScan(int workers = 4, IndexingPipeline* external = nullptr)
    {
        Database& db = TestDb::instance().db();
        auto known = db.loadFileStates();
        PipelineOptions po;
        po.documentsRoot = root.string();
        po.workers = workers;
        po.queueCapacity = 4;
        po.dbBatchSize = 3;
        IndexingPipeline local(db, *index, embedder, parser, chunker, po);
        IndexingPipeline& p = external ? *external : local;
        return p.run([&](const IndexingPipeline::Sink& sink) {
            std::set<std::string> seen;
            for (const auto& e : fs::recursive_directory_iterator(root))
            {
                if (!e.is_regular_file()) continue;
                const std::string path = e.path().string();
                seen.insert(path);
                FileTask t{path, static_cast<long long>(e.file_size()), mtimeNs(e.path()), std::nullopt};
                if (auto it = known.find(path); it != known.end())
                {
                    if (it->second.size == t.size && it->second.mtimeNs == t.mtimeNs) continue;
                    t.previous = it->second;
                }
                if (!sink.submit(std::move(t))) return;
            }
            for (const auto& [path, st] : known)
                if (!seen.count(path) && !sink.submitDelete(path)) return;
        });
    }

    // FAISS ids must be exactly the chunk ids in PostgreSQL.
    void expectIndexMatchesDb()
    {
        Database& db = TestDb::instance().db();
        std::set<long long> dbIds;
        db.forEachEmbedding(kDim, [&](long long id, long long, const float*) { dbIds.insert(id); });
        EXPECT_EQ(index->size(), static_cast<long long>(dbIds.size()));
        for (long long id : dbIds) EXPECT_GE(index->documentOf(id), 1) << "chunk " << id << " missing from FAISS";
    }

    fs::path root;
    FakeEmbedder embedder;
    ParserRegistry registry = ParserRegistry::withDefaults();
    DocumentParser parser{registry};
    Chunker chunker{tok(), 40, 10};
    std::unique_ptr<VectorIndex> index;
};

std::string longText(const std::string& topic, int sentences)
{
    std::string s;
    for (int i = 0; i < sentences; ++i)
        s += "Sentence " + std::to_string(i) + " is about " + topic + " and nothing else at all. ";
    return s;
}
} // namespace

TEST_F(PipelineTest, IndexesNewFilesWithMultipleWorkers)
{
    for (int i = 0; i < 12; ++i) write("notes/doc" + std::to_string(i) + ".txt", longText("topic " + std::to_string(i), 12));
    write("readme.md", "# Title here\n\nSome markdown body text.");
    const PipelineStats s = runScan(4);
    EXPECT_TRUE(s.fatalError.empty()) << s.fatalError;
    EXPECT_EQ(s.inserted, 13);
    EXPECT_EQ(s.failed, 0);
    EXPECT_GT(s.chunksAdded, 13); // long docs split into several chunks
    EXPECT_GE(s.batches, 2);      // dbBatchSize 3 forces several transactions
    EXPECT_EQ(TestDb::instance().db().documentCount(), 13);
    EXPECT_EQ(TestDb::instance().db().chunkCount(), s.chunksAdded);
    expectIndexMatchesDb();

    // metadata: category from first directory, title from markdown heading
    auto states = TestDb::instance().db().loadFileStates();
    auto doc = TestDb::instance().db().getDocument(states.at((root / "notes/doc0.txt").string()).documentId);
    ASSERT_TRUE(doc);
    EXPECT_EQ(doc->category, "notes");
    auto md = TestDb::instance().db().getDocument(states.at((root / "readme.md").string()).documentId);
    ASSERT_TRUE(md);
    EXPECT_EQ(md->title, "Title here");
}

TEST_F(PipelineTest, IncrementalChangedUnchangedDeleted)
{
    write("notes/a.txt", longText("alpha", 6));
    write("notes/b.txt", longText("beta", 6));
    write("notes/c.txt", longText("gamma", 6));
    ASSERT_EQ(runScan().inserted, 3);
    const int callsAfterFirst = embedder.calls.load();

    // Second scan with nothing changed queues nothing.
    PipelineStats s = runScan();
    EXPECT_EQ(s.queued, 0);
    EXPECT_EQ(embedder.calls.load(), callsAfterFirst);

    // a: content changed; b: only mtime changed (same bytes); c: deleted
    write("notes/a.txt", longText("alpha changed", 9));
    fs::last_write_time(root / "notes/b.txt", fs::last_write_time(root / "notes/b.txt") + std::chrono::seconds(5));
    fs::remove(root / "notes/c.txt");
    s = runScan();
    EXPECT_TRUE(s.fatalError.empty()) << s.fatalError;
    EXPECT_EQ(s.updated, 1);
    EXPECT_EQ(s.touched, 1);
    EXPECT_EQ(s.deleted, 1);
    EXPECT_GT(s.chunksRemoved, 0);
    EXPECT_EQ(embedder.calls.load(), callsAfterFirst + 1); // only a.txt re-embedded
    EXPECT_EQ(TestDb::instance().db().documentCount(), 2);
    expectIndexMatchesDb();

    auto states = TestDb::instance().db().loadFileStates();
    EXPECT_EQ(states.at((root / "notes/b.txt").string()).mtimeNs, mtimeNs(root / "notes/b.txt"));
    EXPECT_FALSE(states.count((root / "notes/c.txt").string()));
}

TEST_F(PipelineTest, SkipsDuplicateContent)
{
    const std::string same = longText("duplicated", 5);
    write("notes/one.txt", same);
    write("notes/two.txt", same);
    write("other/three.txt", same);
    write("notes/unique.txt", longText("unique", 5));
    const PipelineStats s = runScan(4);
    EXPECT_TRUE(s.fatalError.empty()) << s.fatalError;
    EXPECT_EQ(s.inserted, 2);
    EXPECT_EQ(s.duplicates, 2);
    EXPECT_EQ(TestDb::instance().db().documentCount(), 2);
    expectIndexMatchesDb();
}

TEST_F(PipelineTest, CorruptAndUnsupportedFilesDoNotStopTheRun)
{
    write("notes/good.txt", longText("fine", 4));
    write("notes/broken.pdf", "%PDF-1.7 this is not really a pdf");
    write("notes/broken.docx", "PK\x03\x04 truncated zip");
    write("notes/empty.txt", "");
    write("notes/binary.txt", std::string("\x00\x01\x02\x03\xff\xfe", 6));
    const PipelineStats s = runScan(3);
    EXPECT_TRUE(s.fatalError.empty()) << s.fatalError;
    EXPECT_EQ(s.inserted, 1);
    EXPECT_EQ(s.failed, 4);
    EXPECT_EQ(s.failures.size(), 4u);
    EXPECT_EQ(TestDb::instance().db().documentCount(), 1);
    expectIndexMatchesDb();
}

TEST_F(PipelineTest, FailedReparseKeepsPreviousVersion)
{
    write("notes/x.txt", longText("original", 4));
    ASSERT_EQ(runScan().inserted, 1);
    const long long chunksBefore = TestDb::instance().db().chunkCount();
    write("notes/x.txt", std::string("\x00\x01\x02\x03", 4)); // now binary garbage
    const PipelineStats s = runScan();
    EXPECT_EQ(s.failed, 1);
    EXPECT_EQ(TestDb::instance().db().documentCount(), 1);
    EXPECT_EQ(TestDb::instance().db().chunkCount(), chunksBefore);
    expectIndexMatchesDb();
}

TEST_F(PipelineTest, StopShutsDownCleanly)
{
    Database& db = TestDb::instance().db();
    PipelineOptions po;
    po.documentsRoot = root.string();
    po.workers = 2;
    po.queueCapacity = 2;
    po.dbBatchSize = 2;
    IndexingPipeline p(db, *index, embedder, parser, chunker, po);
    std::atomic<int> submitted{0};
    const PipelineStats s = p.run([&](const IndexingPipeline::Sink& sink) {
        // An endless producer: only stop() can end it.
        for (int i = 0;; ++i)
        {
            const std::string path = (root / ("notes/gen" + std::to_string(i) + ".txt")).string();
            std::ofstream(path) << "Generated document number " << i << " about stopping.";
            if (!sink.submit(FileTask{path, 10, i, std::nullopt})) return;
            if (++submitted == 6) p.stop();
        }
    });
    EXPECT_TRUE(s.cancelled);
    EXPECT_EQ(submitted.load(), 6);
    EXPECT_EQ(s.inserted, 6); // everything already queued was committed
    EXPECT_EQ(db.documentCount(), 6);
    expectIndexMatchesDb();
}
