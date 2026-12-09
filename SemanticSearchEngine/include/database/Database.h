#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

#include "database/Pg.h"

struct Config;

// Metadata filters (all optional, combined with AND). Matching is case-insensitive.
struct MetadataFilter
{
    std::optional<std::string> author;
    std::optional<std::string> category;
    std::optional<std::string> tag;
    std::optional<std::string> fileType;

    bool empty() const { return !author && !category && !tag && !fileType; }
    std::string cacheKey() const;
};

// What the incremental scanner needs to know about an indexed file.
struct FileState
{
    long long documentId = 0;
    long long size = 0;
    long long mtimeNs = 0;
    std::string contentHash;
};

struct DocumentMeta
{
    std::string title;
    std::string fileType;
    std::string author = "Unknown";
    std::string category = "General";
    std::vector<std::string> tags;
};

struct DocumentRecord
{
    long long id = 0;
    std::string filePath;
    std::string title;
    std::string fileType;
    std::string author;
    std::string category;
    std::vector<std::string> tags;
    long long fileSize = 0;
    long long mtimeNs = 0;
    std::string modifiedAt; // ISO-8601 UTC
    std::string indexedAt;  // ISO-8601 UTC
    std::string contentHash;
    int chunkCount = 0;
};

struct ChunkRow
{
    long long id = 0;
    long long documentId = 0;
    int chunkIndex = 0;
    std::string content;
};

struct ChunkData
{
    int index = 0;
    std::string text;
    int tokenCount = 0;
    std::vector<float> embedding;
};

// --- writer operations (applied in one transaction per batch) ---
struct UpsertOp
{
    std::string path;
    long long size = 0;
    long long mtimeNs = 0;
    std::string contentHash;
    DocumentMeta meta;
    std::vector<ChunkData> chunks;
};
struct TouchOp // content unchanged (same hash): refresh size/mtime/metadata only
{
    std::string path;
    long long size = 0;
    long long mtimeNs = 0;
    DocumentMeta meta;
};
struct DeleteOp
{
    std::string path;
};
using WriteOp = std::variant<UpsertOp, TouchOp, DeleteOp>;

struct OpResult
{
    enum class Outcome
    {
        Inserted,
        Updated,
        Touched,
        Deleted,
        Duplicate,
        Missing
    };
    Outcome outcome = Outcome::Missing;
    long long documentId = 0;
    std::string duplicateOf;                // for Duplicate
    std::vector<long long> removedChunkIds; // vectors to remove from the index
    std::vector<long long> newChunkIds;     // same order as UpsertOp::chunks
};

struct BatchResult
{
    std::vector<OpResult> results; // same order as the ops
    long long generation = 0;      // index generation after commit
};

struct KeywordHit
{
    long long chunkId = 0;
    long long documentId = 0;
    float rank = 0;
};

struct HistoryEntry
{
    std::string query;
    std::string searchedAt;
    int resultCount = 0;
    double latencyMs = -1;
};

class Database
{
public:
    Database(const pg::ConnectionSpec& spec, int poolSize);
    static std::unique_ptr<Database> fromConfig(const Config& config);

    pg::Pool& pool() { return pool_; }

    // Applies sql/migrations/*.sql not yet recorded in schema_migrations, in file-name
    // order, each in its own transaction, under an advisory lock. Returns applied names.
    std::vector<std::string> migrate(const std::string& migrationsDir);

    // ---- incremental indexing state
    std::unordered_map<std::string, FileState> loadFileStates();
    std::unordered_set<std::string> loadExcludedPaths();
    void unexcludePath(const std::string& path);
    // Another indexed file with this content hash, if any.
    std::optional<long long> documentIdForPath(const std::string& path);
    bool ping(); // true if a pooled connection can run a query
    std::optional<std::string> pathWithHash(const std::string& hash, const std::string& excludingPath);

    // ---- writer
    BatchResult applyBatch(const std::vector<WriteOp>& ops);
    long long generation();

    // ---- deletion through the API: removes the document and excludes its path from scans.
    struct DeletedDocument
    {
        std::string path;
        std::vector<long long> chunkIds;
        long long generation = 0;
    };
    std::optional<DeletedDocument> deleteDocument(long long documentId);

    // ---- vector index rebuild: streams every chunk embedding in id order.
    void forEachEmbedding(int dimension,
                          const std::function<void(long long chunkId, long long docId, const float* v)>& fn);
    long long chunkCount();
    long long documentCount();

    // ---- search support
    long long countFilteredChunks(const MetadataFilter& f);
    std::vector<long long> filteredChunkIds(const MetadataFilter& f);
    std::unordered_set<long long> filteredDocumentIds(const MetadataFilter& f);
    std::vector<KeywordHit> keywordSearch(const std::string& query, const MetadataFilter& f, int limit);
    std::unordered_map<long long, ChunkRow> getChunks(const std::vector<long long>& ids);
    // First chunk (chunk_index 0) of each document, keyed by document id.
    std::unordered_map<long long, ChunkRow> firstChunks(const std::vector<long long>& documentIds);
    std::unordered_map<long long, DocumentRecord> getDocuments(const std::vector<long long>& ids);
    // Documents matching the filter, newest file first. total = all matches.
    std::vector<DocumentRecord> listDocuments(const MetadataFilter& f, int limit, int offset, long long* total);
    std::optional<DocumentRecord> getDocument(long long id);

    // ---- autocomplete sources
    std::vector<std::string> allTitles();
    void forEachChunkText(const std::function<void(const std::string&)>& fn);

    // ---- search history
    void saveSearch(const std::string& query, int resultCount, double latencyMs);
    std::vector<HistoryEntry> history(int limit, int offset, long long* total);
    std::pair<long long, double> searchStats(); // total queries, average result count

    // Little-endian float32 <-> bytea helpers (exposed for tests).
    static std::string encodeEmbedding(const std::vector<float>& v);
    static std::vector<float> decodeEmbedding(const std::string& bytes);

private:
    pg::Pool pool_;
};
