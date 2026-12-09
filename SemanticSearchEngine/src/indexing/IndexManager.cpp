#include "indexing/IndexManager.h"

#include <filesystem>

#include "indexing/IndexStore.h"
#include "indexing/Scanner.h"
#include "parser/ParserRegistry.h"
#include "util/Log.h"

namespace fs = std::filesystem;

IndexManager::IndexManager(Database& db, VectorIndex& index, const IEmbedder& embedder, const DocumentParser& parser,
                           const Chunker& chunker, const ParserRegistry& registry, IndexManagerOptions options)
    : db_(db), index_(index), embedder_(embedder), parser_(parser), chunker_(chunker), registry_(registry),
      options_(std::move(options))
{
    options_.documentsRoot = normalizePath(options_.documentsRoot);
}

IndexManager::~IndexManager() { stopBackground(); }

IndexRunReport IndexManager::rescan(bool full, const std::string& trigger)
{
    return run(RunInput{full, trigger, std::nullopt});
}

IndexRunReport IndexManager::indexFiles(const std::vector<std::string>& paths, const std::string& trigger)
{
    return run(RunInput{false, trigger, paths});
}

IndexRunReport IndexManager::run(const RunInput& input)
{
    std::lock_guard<std::mutex> runLock(runMutex_);
    IndexRunReport report;
    report.trigger = input.trigger;
    report.full = input.full;
    report.startedAt = logging::utcTimestamp();
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        running_ = true;
        currentTrigger_ = input.trigger;
    }

    IndexPlan plan;
    try
    {
        const auto known = db_.loadFileStates();
        if (input.paths)
        {
            for (const auto& raw : *input.paths)
            {
                const std::string path = normalizePath(raw);
                db_.unexcludePath(path);
                const auto it = known.find(path);
                const auto f = statFile(path);
                if (!f)
                {
                    if (it != known.end()) plan.deletions.push_back(path);
                    continue;
                }
                FileTask t{path, f->size, f->mtimeNs, std::nullopt};
                if (it != known.end()) t.previous = it->second;
                plan.tasks.push_back(std::move(t));
            }
            report.scanned = static_cast<long long>(input.paths->size());
        }
        else
        {
            ScanResult scan = scanDirectory(options_.documentsRoot, registry_, options_.excludeDirs);
            for (const auto& e : scan.errors) LOG_WARN("indexer", "scan: " << e);
            if (!scan.errors.empty()) LOG_WARN("indexer", "scan had errors: not removing missing files this run");
            plan = planIncremental(scan.files, known, db_.loadExcludedPaths(), input.full, scan.errors.empty());
            report.scanned = static_cast<long long>(scan.files.size());
            report.unsupported = scan.unsupported;
            report.scanErrors = std::move(scan.errors);
        }
        report.unchanged = plan.unchanged;
        report.excluded = plan.excluded;

        // Skip files that already failed (or were duplicates) and have not changed since.
        std::unordered_map<std::string, std::pair<long long, long long>> attempted;
        {
            std::vector<FileTask> keep;
            keep.reserve(plan.tasks.size());
            for (auto& t : plan.tasks)
            {
                const auto sig = std::make_pair(t.size, t.mtimeNs);
                const auto f = failedFiles_.find(t.path);
                const auto d = duplicateFiles_.find(t.path);
                // Remembered duplicates are re-checked when this run deletes something:
                // the deleted file may be the original they duplicated.
                const bool known = (f != failedFiles_.end() && f->second == sig) ||
                                   (plan.deletions.empty() && d != duplicateFiles_.end() && d->second == sig);
                if (!input.full && !input.paths && known)
                {
                    ++report.knownFailures;
                    continue;
                }
                attempted[t.path] = {t.size, t.mtimeNs};
                keep.push_back(std::move(t));
            }
            plan.tasks = std::move(keep);
        }
        for (const auto& d : plan.deletions)
        {
            failedFiles_.erase(d);
            duplicateFiles_.erase(d);
        }

        PipelineOptions po;
        po.documentsRoot = options_.documentsRoot;
        po.workers = options_.workers;
        po.queueCapacity = options_.queueCapacity;
        po.dbBatchSize = options_.dbBatchSize;
        IndexingPipeline pipeline(db_, index_, embedder_, parser_, chunker_, po);
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            activePipeline_ = &pipeline;
            if (stopping_) pipeline.stop();
        }
        // Each committed batch is immediately searchable: tell the caches.
        const auto onBatch = [this](long long generation) { notify(generation); };
        // Phase 1: deletions, committed before any new file is hashed, so a file whose
        // bytes equal a file deleted in this run is not mistaken for its duplicate.
        if (!plan.deletions.empty())
        {
            report.stats = pipeline.run(
                [&](const IndexingPipeline::Sink& sink)
                {
                    for (auto& d : plan.deletions)
                        if (!sink.submitDelete(d)) return;
                },
                onBatch);
        }
        // Phase 2: new and changed files.
        bool stopRequested = false;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            stopRequested = stopping_;
        }
        if (!plan.tasks.empty() && report.stats.fatalError.empty() && !report.stats.cancelled && !stopRequested)
        {
            report.stats.merge(pipeline.run(
                [&](const IndexingPipeline::Sink& sink)
                {
                    for (auto& t : plan.tasks)
                        if (!sink.submit(std::move(t))) return;
                },
                onBatch));
        }
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            activePipeline_ = nullptr;
        }
        if (!report.stats.fatalError.empty()) report.error = report.stats.fatalError;
        // A deleted or changed file may have been the original that others duplicated:
        // forget remembered duplicates so the next scan re-checks them.
        if (report.stats.deleted > 0 || report.stats.updated > 0) duplicateFiles_.clear();
        for (const auto& [path, sig] : attempted)
        {
            failedFiles_.erase(path);
            duplicateFiles_.erase(path);
        }
        for (const auto& [path, reason] : report.stats.failures)
            if (auto a = attempted.find(path); a != attempted.end()) failedFiles_[path] = a->second;
        // Duplicates are skipped the same way until they change (a full rescan re-checks them).
        for (const auto& path : report.stats.duplicatePaths)
            if (auto a = attempted.find(path); a != attempted.end()) duplicateFiles_[path] = a->second;

        if (report.stats.batches > 0)
        {
            if (index_.needsCompaction())
            {
                rebuildLocked();
                report.compacted = true;
            }
            else
            {
                index_.save(options_.indexPath, report.stats.generation);
            }
        }
    }
    catch (const std::exception& e)
    {
        report.error = e.what();
        LOG_ERROR("indexer", input.trigger << " run failed: " << e.what());
        std::lock_guard<std::mutex> lock(stateMutex_);
        activePipeline_ = nullptr;
    }

    const PipelineStats& s = report.stats;
    LOG_INFO("indexer", input.trigger << (input.full ? " full" : "") << " run: scanned=" << report.scanned
                                      << " unchanged=" << report.unchanged << " inserted=" << s.inserted
                                      << " updated=" << s.updated << " touched=" << s.touched
                                      << " deleted=" << s.deleted << " duplicates=" << s.duplicates
                                      << " failed=" << s.failed << " chunks+=" << s.chunksAdded
                                      << " chunks-=" << s.chunksRemoved << " in " << s.seconds << "s");
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        running_ = false;
        currentTrigger_.clear();
        ++runs_;
        last_ = report;
    }
    return report;
}

std::optional<Database::DeletedDocument> IndexManager::deleteDocument(long long documentId)
{
    std::lock_guard<std::mutex> runLock(runMutex_);
    auto deleted = db_.deleteDocument(documentId);
    if (!deleted) return std::nullopt;
    duplicateFiles_.clear(); // its duplicates may now be indexable
    index_.remove(deleted->chunkIds);
    notify(deleted->generation);
    if (index_.needsCompaction())
        rebuildLocked();
    else
        index_.save(options_.indexPath, deleted->generation);
    return deleted;
}

void IndexManager::rebuildVectorIndex()
{
    std::lock_guard<std::mutex> runLock(runMutex_);
    rebuildLocked();
}

void IndexManager::rebuildLocked()
{
    // runMutex_ is held, so no writer can commit between reading the generation
    // and streaming the embeddings.
    const long long generation = db_.generation();
    auto fresh = rebuildFromDatabase(db_, index_.options());
    index_.swap(*fresh); // searches see either the old or the new index, never a mix
    index_.save(options_.indexPath, generation);
    LOG_INFO("indexer", "rebuilt vector index from PostgreSQL: " << index_.describe());
    notify(generation);
}

void IndexManager::addChangeListener(std::function<void(long long)> fn)
{
    std::lock_guard<std::mutex> lock(listenersMutex_);
    listeners_.push_back(std::move(fn));
}

void IndexManager::notify(long long generation)
{
    std::vector<std::function<void(long long)>> copy;
    {
        std::lock_guard<std::mutex> lock(listenersMutex_);
        copy = listeners_;
    }
    for (auto& fn : copy) fn(generation);
}

bool IndexManager::requestRescan(bool full, const std::string& trigger)
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    if (stopping_) return false;
    const bool fresh = !queued_;
    queued_ = true;
    queuedFull_ = queuedFull_ || full;
    if (fresh) queuedTrigger_ = trigger;
    wake_.notify_one();
    return fresh;
}

void IndexManager::startBackground()
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    if (background_.joinable()) return;
    stopping_ = false;
    background_ = std::thread([this] { backgroundLoop(); });
}

void IndexManager::stopBackground()
{
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        stopping_ = true;
        if (activePipeline_) activePipeline_->stop();
        wake_.notify_all();
    }
    if (background_.joinable()) background_.join();
}

void IndexManager::backgroundLoop()
{
    for (;;)
    {
        RunInput input;
        {
            std::unique_lock<std::mutex> lock(stateMutex_);
            wake_.wait(lock, [this] { return stopping_ || queued_; });
            if (stopping_) return;
            input.full = queuedFull_;
            input.trigger = queuedTrigger_;
            queued_ = false;
            queuedFull_ = false;
            // Mark running in the same critical section, so status() never shows
            // "idle" between taking the request and starting the run.
            running_ = true;
            currentTrigger_ = input.trigger;
        }
        run(input); // errors are logged and recorded in status().last
    }
}

IndexManager::Status IndexManager::status() const
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    Status s;
    s.running = running_;
    s.queued = queued_;
    s.currentTrigger = currentTrigger_;
    s.runs = runs_;
    s.last = last_;
    return s;
}
