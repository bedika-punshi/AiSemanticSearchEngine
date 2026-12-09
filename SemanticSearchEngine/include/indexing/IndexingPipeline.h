#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "database/Database.h"
#include "util/BoundedQueue.h"

class Chunker;
class DocumentParser;
class IEmbedder;
class VectorIndex;

// One file the producer wants (re)indexed.
struct FileTask
{
    std::string path;
    long long size = 0;
    long long mtimeNs = 0;
    std::optional<FileState> previous; // set if the path is already indexed
};

struct PipelineOptions
{
    std::string documentsRoot; // for category-from-directory metadata
    int workers = 4;           // parse/chunk/embed threads
    std::size_t queueCapacity = 64;
    std::size_t dbBatchSize = 64; // documents per writer transaction
};

struct PipelineStats
{
    long long queued = 0;
    long long inserted = 0;
    long long updated = 0;
    long long touched = 0; // content unchanged (same SHA-256), metadata refreshed
    long long deleted = 0;
    long long duplicates = 0;
    long long failed = 0;
    long long chunksAdded = 0;
    long long chunksRemoved = 0;
    long long batches = 0;
    long long generation = 0;
    double seconds = 0;
    double workerParseSeconds = 0; // summed over workers
    double workerEmbedSeconds = 0;
    double writerDbSeconds = 0;
    double writerIndexSeconds = 0;
    std::vector<std::pair<std::string, std::string>> failures; // path, reason
    std::vector<std::string> duplicatePaths;                   // skipped: same bytes as an indexed file
    std::string fatalError;                                    // non-empty if the run was aborted
    bool cancelled = false;

    bool changedIndex() const { return inserted + updated + deleted > 0 || chunksRemoved > 0; }

    // Adds the counts of a later phase of the same run.
    void merge(const PipelineStats& o)
    {
        queued += o.queued;
        inserted += o.inserted;
        updated += o.updated;
        touched += o.touched;
        deleted += o.deleted;
        duplicates += o.duplicates;
        failed += o.failed;
        chunksAdded += o.chunksAdded;
        chunksRemoved += o.chunksRemoved;
        batches += o.batches;
        if (o.batches > 0) generation = o.generation;
        seconds += o.seconds;
        workerParseSeconds += o.workerParseSeconds;
        workerEmbedSeconds += o.workerEmbedSeconds;
        writerDbSeconds += o.writerDbSeconds;
        writerIndexSeconds += o.writerIndexSeconds;
        failures.insert(failures.end(), o.failures.begin(), o.failures.end());
        duplicatePaths.insert(duplicatePaths.end(), o.duplicatePaths.begin(), o.duplicatePaths.end());
        if (fatalError.empty()) fatalError = o.fatalError;
        cancelled = cancelled || o.cancelled;
    }
};

// Producer -> [bounded queue] -> N workers -> [bounded queue] -> 1 writer
//
//  producer thread : runs the caller's producer function, which lists files and
//                    calls submit()/submitDelete()
//  worker threads  : read bytes, SHA-256, skip unchanged/duplicate content early,
//                    parse, chunk, embed (one batched embedder call per document)
//  writer thread   : groups results into batches and applies each batch in one
//                    PostgreSQL transaction, then updates the FAISS index (FAISS
//                    add is not thread-safe, so only this thread writes it)
//
// A failure in one file is logged and counted; it never stops the run. A database
// failure in the writer aborts the run (queues are closed, threads joined).
class IndexingPipeline
{
public:
    struct Sink
    {
        std::function<bool(FileTask)> submit;          // false if the run is stopping
        std::function<bool(std::string)> submitDelete; // path no longer on disk
    };
    using Producer = std::function<void(const Sink&)>;

    IndexingPipeline(Database& db, VectorIndex& index, const IEmbedder& embedder, const DocumentParser& parser,
                     const Chunker& chunker, PipelineOptions options);

    // Runs to completion (or until stop() is called) and returns statistics.
    // onBatchApplied is called on the writer thread after each committed batch.
    PipelineStats run(const Producer& producer, const std::function<void(long long generation)>& onBatchApplied = {});

    // Requests a clean shutdown of a running run(): stops queueing new files,
    // lets in-flight work finish and commits what was produced.
    void stop() { stop_.store(true); }

private:
    // What a worker hands to the writer.
    struct WorkResult
    {
        enum class Kind
        {
            Write,
            Failed,
            Duplicate
        };
        Kind kind = Kind::Write;
        std::string path;
        std::string detail; // failure reason or duplicate-of path
        std::optional<WriteOp> op;
    };
    using TaskQueue = BoundedQueue<FileTask>;
    using ResultQueue = BoundedQueue<WorkResult>;

    WorkResult process(const FileTask& task, PipelineStats& stats, std::mutex& statsMutex) const;
    void workerLoop(TaskQueue& tasks, ResultQueue& results, PipelineStats& stats, std::mutex& statsMutex);
    void writerLoop(ResultQueue& results, TaskQueue& tasks, PipelineStats& stats, std::mutex& statsMutex,
                    const std::function<void(long long)>& onBatchApplied);

    Database& db_;
    VectorIndex& index_;
    const IEmbedder& embedder_;
    const DocumentParser& parser_;
    const Chunker& chunker_;
    PipelineOptions options_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> abort_{false};
};
