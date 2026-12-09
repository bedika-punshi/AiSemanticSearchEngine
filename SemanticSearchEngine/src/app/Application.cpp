#include "app/Application.h"

#include <filesystem>

#include "indexing/Scanner.h"
#include "util/Log.h"

namespace fs = std::filesystem;

Application::Application(Config config) : config_(std::move(config)), registry_(ParserRegistry::withDefaults())
{
    config_.validate();

    db_ = Database::fromConfig(config_);
    db_->migrate(config_.resolve(config_.migrationsDir)); // logs what it applies

    parser_ = std::make_unique<DocumentParser>(registry_, config_.maxFileBytes);

    EmbeddingOptions eo;
    eo.maxSeqLen = static_cast<std::size_t>(config_.maxSeqLen);
    eo.batchSize = static_cast<std::size_t>(config_.embedBatchSize);
    eo.intraOpThreads = config_.ortIntraOpThreads;
    eo.interOpThreads = config_.ortInterOpThreads;
    embedder_.load(config_.resolve(config_.modelPath), config_.resolve(config_.vocabPath), eo);
    chunker_ = std::make_unique<Chunker>(embedder_.tokenizer(), config_.chunkSizeTokens, config_.chunkOverlapTokens);

    fs::create_directories(fs::path(indexPath()).parent_path());
    index_ = loadOrRebuild(indexPath(), vectorIndexOptions(), *db_, &loadReport_);

    IndexManagerOptions mo;
    mo.documentsRoot = documentsRoot();
    mo.indexPath = indexPath();
    mo.excludeDirs = {config_.resolve(config_.indexDir)};
    mo.workers = config_.indexWorkers;
    mo.queueCapacity = static_cast<std::size_t>(config_.queueCapacity);
    mo.dbBatchSize = static_cast<std::size_t>(config_.dbBatchSize);
    manager_ = std::make_unique<IndexManager>(*db_, *index_, embedder_, *parser_, *chunker_, registry_, mo);

    SearchOptions so;
    so.resultCacheCapacity = config_.resultCacheCapacity;
    so.resultCacheTtl = std::chrono::seconds(config_.resultCacheTtlSeconds);
    so.embeddingCacheCapacity = config_.embeddingCacheCapacity;
    so.embeddingCacheTtl = std::chrono::seconds(config_.embeddingCacheTtlSeconds);
    so.prefilterMaxSubset = config_.prefilterMaxSubset;
    so.rrfK = config_.rrfK;
    search_ = std::make_unique<SearchService>(*db_, *index_, embedder_, so);
    // Any committed change to documents/chunks/vectors makes cached results stale.
    autocomplete_ = std::make_unique<Autocomplete>(*db_);
    manager_->addChangeListener(
        [this](long long)
        {
            search_->invalidateResults();
            autocomplete_->markStale();
        });
}

Application::~Application()
{
    if (manager_) manager_->stopBackground();
}

std::string Application::documentsRoot() const { return normalizePath(config_.resolve(config_.documentsDir)); }

std::string Application::indexPath() const
{
    return (fs::path(config_.resolve(config_.indexDir)) / ("vectors-" + config_.indexType + ".faiss")).string();
}

VectorIndexOptions Application::vectorIndexOptions() const
{
    VectorIndexOptions o;
    o.type = parseIndexType(config_.indexType);
    o.dimension = embedder_.dimension();
    o.hnswM = config_.hnswM;
    o.hnswEfConstruction = config_.hnswEfConstruction;
    o.hnswEfSearch = config_.hnswEfSearch;
    o.ivfNlist = config_.ivfNlist;
    o.ivfNprobe = config_.ivfNprobe;
    return o;
}
