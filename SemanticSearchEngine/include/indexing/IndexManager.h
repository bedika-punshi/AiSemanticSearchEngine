#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "database/Database.h"
#include "indexing/IndexingPipeline.h"
#include "indexing/VectorIndex.h"

class Chunker;
class DocumentParser;
class IEmbedder;
class ParserRegistry;

struct IndexManagerOptions
{
    std::string documentsRoot;
    std::string indexPath; // FAISS file, saved after every run that changed something
    std::vector<std::string> excludeDirs;
    int workers = 4;
    std::size_t queueCapacity = 64;
    std::size_t dbBatchSize = 64;
};

struct IndexRunReport
{
    std::string trigger; // "startup", "manual", "watcher", "upload", "cli"
    bool full = false;
    std::string startedAt; // ISO-8601 UTC
    long long scanned = 0;
    long long unchanged = 0;
    long long excluded = 0;
    long long knownFailures = 0; // failed/duplicate before and unchanged since: not retried
    long long unsupported = 0;
    std::vector<std::string> scanErrors;
    PipelineStats stats;
    bool compacted = false;
    std::string error; // scan or pipeline failure
};

// Owns all writes to the document store and the vector index:
//  - runs incremental scans (one at a time; requests made while a run is in
//    progress are coalesced into a single follow-up run),
//  - indexes uploaded files, deletes documents,
//  - saves the FAISS file after changes and compacts HNSW tombstones,
//  - notifies listeners (e.g. the result cache) when the searchable data changed.
// Searches never take the manager's lock: VectorIndex and the connection pool are
// safe for concurrent readers while a run is writing.
class IndexManager
{
public:
    IndexManager(Database& db, VectorIndex& index, const IEmbedder& embedder, const DocumentParser& parser,
                 const Chunker& chunker, const ParserRegistry& registry, IndexManagerOptions options);
    ~IndexManager();

    IndexManager(const IndexManager&) = delete;
    IndexManager& operator=(const IndexManager&) = delete;

    // Blocking incremental scan of the documents root.
    IndexRunReport rescan(bool full, const std::string& trigger);

    // Asynchronous: queues a scan on the background thread (startBackground()).
    // Returns false if a scan is already queued (the request is merged into it).
    bool requestRescan(bool full, const std::string& trigger);

    // Blocking: (re)indexes exactly these files (e.g. uploads). Paths that were
    // deleted through the API are allowed back in.
    IndexRunReport indexFiles(const std::vector<std::string>& paths, const std::string& trigger);

    // Removes a document from PostgreSQL and the vector index; its path is excluded
    // from future scans until it is uploaded again.
    std::optional<Database::DeletedDocument> deleteDocument(long long documentId);

    // Replaces the vector index with one rebuilt from the embeddings in PostgreSQL.
    void rebuildVectorIndex();

    void startBackground();
    void stopBackground(); // finishes the current run (stopping its pipeline early)

    // Called after every change to the searchable data, with the new generation.
    void addChangeListener(std::function<void(long long generation)> fn);

    struct Status
    {
        bool running = false;
        bool queued = false;
        std::string currentTrigger;
        long long runs = 0;
        std::optional<IndexRunReport> last;
    };
    Status status() const;

private:
    struct RunInput
    {
        bool full = false;
        std::string trigger;
        std::optional<std::vector<std::string>> paths; // set: index exactly these files
    };
    IndexRunReport run(const RunInput& input); // takes runMutex_
    void rebuildLocked();
    void notify(long long generation);
    void backgroundLoop();

    Database& db_;
    VectorIndex& index_;
    const IEmbedder& embedder_;
    const DocumentParser& parser_;
    const Chunker& chunker_;
    const ParserRegistry& registry_;
    IndexManagerOptions options_;

    std::mutex runMutex_;                        // one writer at a time
    IndexingPipeline* activePipeline_ = nullptr; // guarded by stateMutex_

    mutable std::mutex stateMutex_;
    std::condition_variable wake_;
    bool running_ = false;
    std::string currentTrigger_;
    long long runs_ = 0;
    std::optional<IndexRunReport> last_;
    bool queued_ = false;
    bool queuedFull_ = false;
    std::string queuedTrigger_;
    bool stopping_ = false;
    std::thread background_;

    // Files that failed to parse or duplicated another file's bytes, by (size, mtime):
    // not retried until they change (or a full rescan). Guarded by runMutex_.
    std::unordered_map<std::string, std::pair<long long, long long>> failedFiles_;
    std::unordered_map<std::string, std::pair<long long, long long>> duplicateFiles_;

    std::mutex listenersMutex_;
    std::vector<std::function<void(long long)>> listeners_;
};
