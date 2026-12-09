#pragma once

#include <cstddef>
#include <map>
#include <string>

// All runtime settings. Every field can be set through an environment variable
// (name in the comment). Values from a .env file are applied only for variables
// that are not already set in the real environment.
struct Config
{
    // --- paths ---
    std::string homeDir;       // SSE_HOME (base for relative paths; auto-detected)
    std::string documentsDir;  // DOCUMENTS_DIR
    std::string modelPath;     // MODEL_PATH
    std::string vocabPath;     // VOCAB_PATH
    std::string indexDir;      // INDEX_DIR
    std::string migrationsDir; // MIGRATIONS_DIR

    // --- database ---
    std::string dbHost = "localhost";       // DB_HOST
    std::string dbPort = "5432";            // DB_PORT
    std::string dbName = "semantic_search"; // DB_NAME
    std::string dbUser = "postgres";        // DB_USER
    std::string dbPassword;                 // DB_PASSWORD (no default)
    int dbPoolSize = 8;                     // DB_POOL_SIZE
    int dbBatchSize = 64;                   // DB_BATCH_SIZE (documents per writer transaction)

    // --- embedding ---
    int maxSeqLen = 256;       // MAX_SEQ_LEN (model input limit incl. [CLS]/[SEP])
    int embedBatchSize = 16;   // EMBED_BATCH_SIZE (chunks per ONNX Run call)
    int ortIntraOpThreads = 1; // ORT_INTRA_OP_THREADS
    int ortInterOpThreads = 1; // ORT_INTER_OP_THREADS

    // --- chunking ---
    int chunkSizeTokens = 200;   // CHUNK_SIZE_TOKENS
    int chunkOverlapTokens = 50; // CHUNK_OVERLAP_TOKENS

    // --- indexing pipeline ---
    int indexWorkers = 4;                        // INDEX_WORKERS
    int queueCapacity = 64;                      // QUEUE_CAPACITY
    std::string watchMode = "auto";              // WATCH_MODE: auto | inotify | poll | off
    int watchIntervalMs = 2000;                  // WATCH_INTERVAL_MS (poll interval / inotify debounce)
    long long maxFileBytes = 50LL * 1024 * 1024; // MAX_FILE_BYTES

    // --- vector index ---
    std::string indexType = "flat"; // INDEX_TYPE: flat | hnsw | ivf
    int hnswM = 32;                 // HNSW_M
    int hnswEfConstruction = 200;   // HNSW_EF_CONSTRUCTION
    int hnswEfSearch = 64;          // HNSW_EF_SEARCH
    int ivfNlist = 64;              // IVF_NLIST
    int ivfNprobe = 8;              // IVF_NPROBE

    // --- search ---
    int prefilterMaxSubset = 20000; // PREFILTER_MAX_SUBSET (above this, use adaptive overfetch)
    int rrfK = 60;                  // RRF_K
    int maxResultsLimit = 100;      // MAX_RESULTS_LIMIT

    // --- caches ---
    std::size_t resultCacheCapacity = 1024;    // RESULT_CACHE_CAPACITY (0 disables)
    int resultCacheTtlSeconds = 300;           // RESULT_CACHE_TTL_SECONDS
    std::size_t embeddingCacheCapacity = 4096; // EMBEDDING_CACHE_CAPACITY (0 disables)
    int embeddingCacheTtlSeconds = 3600;       // EMBEDDING_CACHE_TTL_SECONDS

    // --- API ---
    int apiPort = 8080;                             // API_PORT
    int apiThreads = 0;                             // API_THREADS (0 = hardware concurrency)
    long long maxRequestBytes = 20LL * 1024 * 1024; // MAX_REQUEST_BYTES
    std::string corsOrigin = "*";                   // CORS_ORIGIN

    // Loads .env (if found) and then reads the environment.
    static Config fromEnvironment();

    // Reads KEY=VALUE lines. Exposed for tests.
    static std::map<std::string, std::string> parseDotEnv(const std::string& text);

    // Resolves a possibly-relative path against homeDir.
    std::string resolve(const std::string& path) const;

    // Throws std::invalid_argument with a readable message on bad values.
    void validate() const;

    // One-line-per-setting description, passwords masked.
    std::string describe() const;
};
