#include "indexing/IndexingPipeline.h"

#include <chrono>
#include <stdexcept>
#include <thread>
#include <variant>

#include "chunking/Chunker.h"
#include "embedding/IEmbedder.h"
#include "indexing/Metadata.h"
#include "indexing/VectorIndex.h"
#include "parser/DocumentParser.h"
#include "util/Log.h"
#include "util/Sha256.h"

namespace
{
using Clock = std::chrono::steady_clock;
double secondsSince(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }

void recordFailure(PipelineStats& s, const std::string& path, const std::string& reason)
{
    ++s.failed;
    s.failures.emplace_back(path, reason);
}
} // namespace

IndexingPipeline::IndexingPipeline(Database& db, VectorIndex& index, const IEmbedder& embedder,
                                   const DocumentParser& parser, const Chunker& chunker, PipelineOptions options)
    : db_(db), index_(index), embedder_(embedder), parser_(parser), chunker_(chunker), options_(std::move(options))
{
    if (options_.workers < 1) throw std::invalid_argument("workers must be >= 1");
}

IndexingPipeline::WorkResult IndexingPipeline::process(const FileTask& task, PipelineStats& stats,
                                                       std::mutex& statsMutex) const
{
    WorkResult r;
    r.path = task.path;
    const auto t0 = Clock::now();

    const std::string bytes = parser_.readFile(task.path); // ParseError on size/IO problems
    const std::string hash = sha256::hex(bytes);

    // Same path, same bytes: only mtime/metadata may have changed -> no re-embedding.
    const bool unchanged = task.previous && task.previous->contentHash == hash;

    // Identical content already indexed under another path: skip before the expensive work.
    if (!unchanged)
    {
        if (auto other = db_.pathWithHash(hash, task.path))
        {
            r.kind = WorkResult::Kind::Duplicate;
            r.detail = *other;
            if (task.previous) r.op = WriteOp{DeleteOp{task.path}}; // old version of this path is stale
            return r;
        }
    }

    const ParsedContent parsed = parser_.parseBytes(bytes, task.path);
    const DocumentMeta meta = resolveMetadata(task.path, options_.documentsRoot, parsed);

    if (unchanged)
    {
        r.op = WriteOp{TouchOp{task.path, task.size, task.mtimeNs, meta}};
        std::lock_guard<std::mutex> lock(statsMutex);
        stats.workerParseSeconds += secondsSince(t0);
        return r;
    }

    std::vector<Chunk> chunks = chunker_.split(parsed.text);
    if (chunks.empty()) throw ParseError("no indexable text after chunking");
    const double parseSeconds = secondsSince(t0);

    const auto t1 = Clock::now();
    std::vector<std::string> texts;
    texts.reserve(chunks.size());
    for (const auto& c : chunks) texts.push_back(c.text);
    std::vector<std::vector<float>> vectors = embedder_.embedBatch(texts);
    if (vectors.size() != chunks.size()) throw std::runtime_error("embedder returned wrong number of vectors");
    const double embedSeconds = secondsSince(t1);

    UpsertOp up;
    up.path = task.path;
    up.size = task.size;
    up.mtimeNs = task.mtimeNs;
    up.contentHash = hash;
    up.meta = meta;
    up.chunks.reserve(chunks.size());
    for (size_t i = 0; i < chunks.size(); ++i)
    {
        if (static_cast<int>(vectors[i].size()) != embedder_.dimension())
            throw std::runtime_error("embedding has wrong dimension");
        up.chunks.push_back(
            ChunkData{chunks[i].index, std::move(chunks[i].text), chunks[i].tokenCount, std::move(vectors[i])});
    }
    r.op = WriteOp{std::move(up)};
    std::lock_guard<std::mutex> lock(statsMutex);
    stats.workerParseSeconds += parseSeconds;
    stats.workerEmbedSeconds += embedSeconds;
    return r;
}

void IndexingPipeline::workerLoop(TaskQueue& tasks, ResultQueue& results, PipelineStats& stats, std::mutex& statsMutex)
{
    while (auto task = tasks.pop())
    {
        if (abort_.load()) continue; // drain without work after a fatal writer error
        WorkResult r;
        try
        {
            r = process(*task, stats, statsMutex);
        }
        catch (const std::exception& e)
        {
            // Per-file error: log, count, keep going. A previously indexed version stays.
            r = WorkResult{};
            r.kind = WorkResult::Kind::Failed;
            r.path = task->path;
            r.detail = e.what();
        }
        if (!results.push(std::move(r))) break; // writer gone
    }
}

void IndexingPipeline::writerLoop(ResultQueue& results, TaskQueue& tasks, PipelineStats& stats, std::mutex& statsMutex,
                                  const std::function<void(long long)>& onBatchApplied)
{
    std::vector<WriteOp> batch;
    std::vector<std::string> batchPaths;

    auto flush = [&]()
    {
        if (batch.empty()) return;
        const auto t0 = Clock::now();
        BatchResult applied = db_.applyBatch(batch);
        const double dbSeconds = secondsSince(t0);

        const auto t1 = Clock::now();
        long long added = 0, removed = 0;
        for (size_t i = 0; i < batch.size(); ++i)
        {
            const OpResult& res = applied.results[i];
            if (!res.removedChunkIds.empty())
            {
                index_.remove(res.removedChunkIds);
                removed += static_cast<long long>(res.removedChunkIds.size());
            }
            if (const auto* up = std::get_if<UpsertOp>(&batch[i]); up && !res.newChunkIds.empty())
            {
                std::vector<float> flat;
                flat.reserve(up->chunks.size() * static_cast<size_t>(embedder_.dimension()));
                for (const auto& c : up->chunks) flat.insert(flat.end(), c.embedding.begin(), c.embedding.end());
                index_.add(res.newChunkIds, std::vector<long long>(res.newChunkIds.size(), res.documentId), flat);
                added += static_cast<long long>(res.newChunkIds.size());
            }
        }
        const double indexSeconds = secondsSince(t1);
        {
            std::lock_guard<std::mutex> lock(statsMutex);
            for (size_t i = 0; i < applied.results.size(); ++i)
            {
                switch (applied.results[i].outcome)
                {
                    case OpResult::Outcome::Inserted: ++stats.inserted; break;
                    case OpResult::Outcome::Updated: ++stats.updated; break;
                    case OpResult::Outcome::Touched: ++stats.touched; break;
                    case OpResult::Outcome::Deleted: ++stats.deleted; break;
                    case OpResult::Outcome::Duplicate:
                        ++stats.duplicates;
                        stats.duplicatePaths.push_back(batchPaths[i]);
                        LOG_INFO("indexer", "skip duplicate " << batchPaths[i] << " (same SHA-256 as "
                                                              << applied.results[i].duplicateOf << ")");
                        break;
                    case OpResult::Outcome::Missing: break;
                }
            }
            stats.chunksAdded += added;
            stats.chunksRemoved += removed;
            stats.writerDbSeconds += dbSeconds;
            stats.writerIndexSeconds += indexSeconds;
            stats.generation = applied.generation;
            ++stats.batches;
        }
        if (onBatchApplied) onBatchApplied(applied.generation);
        batch.clear();
        batchPaths.clear();
    };

    try
    {
        for (;;)
        {
            // Wait briefly for more work so batches fill up, but never hold results
            // back for long: flush when the queue goes quiet.
            auto item = results.popFor(std::chrono::milliseconds(50));
            if (!item)
            {
                if (results.closedAndEmpty()) break;
                flush();
                continue;
            }
            WorkResult& r = *item;
            if (r.kind == WorkResult::Kind::Failed)
            {
                LOG_WARN("indexer", "skip " << r.path << ": " << r.detail);
                std::lock_guard<std::mutex> lock(statsMutex);
                recordFailure(stats, r.path, r.detail);
                continue;
            }
            if (r.kind == WorkResult::Kind::Duplicate)
            {
                LOG_INFO("indexer", "skip duplicate " << r.path << " (same SHA-256 as " << r.detail << ")");
                {
                    std::lock_guard<std::mutex> lock(statsMutex);
                    ++stats.duplicates;
                    stats.duplicatePaths.push_back(r.path);
                }
                if (!r.op) continue;
            }
            batch.push_back(std::move(*r.op));
            batchPaths.push_back(r.path);
            if (batch.size() >= options_.dbBatchSize) flush();
        }
        flush();
    }
    catch (const std::exception& e)
    {
        LOG_ERROR("indexer", "writer failed, aborting run: " << e.what());
        {
            std::lock_guard<std::mutex> lock(statsMutex);
            stats.fatalError = e.what();
        }
        abort_.store(true);
        tasks.close();
        results.close();
        while (results.pop())
        {
        } // unblock workers waiting to push
    }
}

PipelineStats IndexingPipeline::run(const Producer& producer, const std::function<void(long long)>& onBatchApplied)
{
    const auto t0 = Clock::now();
    stop_.store(false);
    abort_.store(false);
    PipelineStats stats;
    std::mutex statsMutex;
    TaskQueue tasks(options_.queueCapacity);
    ResultQueue results(options_.queueCapacity);

    std::thread writer([&] { writerLoop(results, tasks, stats, statsMutex, onBatchApplied); });
    std::vector<std::thread> workers;
    workers.reserve(static_cast<size_t>(options_.workers));
    for (int i = 0; i < options_.workers; ++i)
        workers.emplace_back([&] { workerLoop(tasks, results, stats, statsMutex); });

    std::thread producerThread(
        [&]
        {
            Sink sink;
            sink.submit = [&](FileTask t)
            {
                if (stop_.load() || abort_.load()) return false;
                if (!tasks.push(std::move(t))) return false;
                std::lock_guard<std::mutex> lock(statsMutex);
                ++stats.queued;
                return true;
            };
            sink.submitDelete = [&](std::string path)
            {
                if (stop_.load() || abort_.load()) return false;
                WorkResult r;
                r.path = path;
                r.op = WriteOp{DeleteOp{std::move(path)}};
                return results.push(std::move(r)); // deletions skip the workers
            };
            try
            {
                producer(sink);
            }
            catch (const std::exception& e)
            {
                LOG_ERROR("indexer", "producer failed: " << e.what());
                std::lock_guard<std::mutex> lock(statsMutex);
                stats.fatalError = std::string("producer: ") + e.what();
            }
            tasks.close(); // no more files: workers exit once the queue drains
        });

    producerThread.join();
    for (auto& w : workers) w.join();
    results.close(); // all workers done: writer drains and exits
    writer.join();

    stats.cancelled = stop_.load();
    stats.seconds = secondsSince(t0);
    return stats;
}
