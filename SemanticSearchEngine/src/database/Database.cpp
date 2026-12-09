#include "database/Database.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "config/Config.h"
#include "util/Log.h"

#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "Embeddings are stored as little-endian float32; big-endian hosts are not supported"
#endif

namespace fs = std::filesystem;

namespace
{
const char* kDocColumns =
    "d.id, d.file_path, d.title, d.file_type, d.author, d.category, d.tags, d.file_size, d.mtime_ns, "
    "to_char(d.modified_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), "
    "to_char(d.indexed_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), d.content_hash, d.chunk_count";

// Parses a Postgres text[] literal produced by the server: {a,"b c"}.
std::vector<std::string> parseTextArray(const std::string& s)
{
    std::vector<std::string> out;
    if (s.size() < 2) return out;
    std::string cur;
    bool quoted = false, inQuotes = false, any = false;
    for (size_t i = 1; i + 1 < s.size(); ++i)
    {
        const char c = s[i];
        if (inQuotes)
        {
            if (c == '\\' && i + 2 < s.size()) cur.push_back(s[++i]);
            else if (c == '"') inQuotes = false;
            else cur.push_back(c);
        }
        else if (c == '"')
        {
            inQuotes = quoted = true;
        }
        else if (c == ',')
        {
            out.push_back(cur);
            cur.clear();
            quoted = false;
        }
        else
        {
            cur.push_back(c);
        }
        any = true;
    }
    if (any || quoted) out.push_back(cur);
    return out;
}

DocumentRecord readDoc(const pg::Result& r, int row)
{
    DocumentRecord d;
    d.id = r.i64(row, 0);
    d.filePath = r.str(row, 1);
    d.title = r.str(row, 2);
    d.fileType = r.str(row, 3);
    d.author = r.str(row, 4);
    d.category = r.str(row, 5);
    d.tags = parseTextArray(r.str(row, 6));
    d.fileSize = r.i64(row, 7);
    d.mtimeNs = r.i64(row, 8);
    d.modifiedAt = r.str(row, 9);
    d.indexedAt = r.str(row, 10);
    d.contentHash = r.str(row, 11);
    d.chunkCount = static_cast<int>(r.i64(row, 12));
    return d;
}

// Appends " AND ..." clauses for the filter; parameters are appended to params.
std::string filterSql(const MetadataFilter& f, std::vector<pg::Param>& params)
{
    std::string sql;
    auto next = [&params]() { return "$" + std::to_string(params.size()); };
    if (f.author)
    {
        params.push_back(pg::Param::text(*f.author));
        sql += " AND lower(d.author) = lower(" + next() + ")";
    }
    if (f.category)
    {
        params.push_back(pg::Param::text(*f.category));
        sql += " AND lower(d.category) = lower(" + next() + ")";
    }
    if (f.tag)
    {
        params.push_back(pg::Param::text(*f.tag));
        sql += " AND d.tags @> ARRAY[lower(" + next() + ")]::text[]";
    }
    if (f.fileType)
    {
        std::string t = *f.fileType;
        if (!t.empty() && t[0] == '.') t.erase(0, 1);
        params.push_back(pg::Param::text(t));
        sql += " AND d.file_type = lower(" + next() + ")";
    }
    return sql;
}

std::vector<std::string> normalisedTags(const std::vector<std::string>& tags)
{
    std::vector<std::string> out;
    for (auto t : tags)
    {
        std::transform(t.begin(), t.end(), t.begin(), [](unsigned char c) { return std::tolower(c); });
        t.erase(0, t.find_first_not_of(" \t"));
        t.erase(t.find_last_not_of(" \t") + 1);
        if (!t.empty() && std::find(out.begin(), out.end(), t) == out.end()) out.push_back(t);
    }
    return out;
}

long long readBigEndianI64(const char* p)
{
    unsigned long long v = 0;
    for (int i = 0; i < 8; ++i) v = (v << 8) | static_cast<unsigned char>(p[i]);
    return static_cast<long long>(v);
}

std::vector<long long> chunkIdsOf(pg::Connection& c, long long docId)
{
    auto r = c.exec("SELECT id FROM chunks WHERE document_id = $1 ORDER BY id", {pg::Param::int64(docId)});
    std::vector<long long> ids;
    ids.reserve(static_cast<size_t>(r.rows()));
    for (int i = 0; i < r.rows(); ++i) ids.push_back(r.i64(i, 0));
    return ids;
}
} // namespace

std::string MetadataFilter::cacheKey() const
{
    auto part = [](const std::optional<std::string>& v) {
        if (!v) return std::string("-");
        std::string s = *v;
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
        return "=" + s;
    };
    return "a" + part(author) + "|c" + part(category) + "|t" + part(tag) + "|f" + part(fileType);
}

Database::Database(const pg::ConnectionSpec& spec, int poolSize) : pool_(spec, poolSize) {}

std::unique_ptr<Database> Database::fromConfig(const Config& c)
{
    pg::ConnectionSpec spec{c.dbHost, c.dbPort, c.dbName, c.dbUser, c.dbPassword};
    return std::make_unique<Database>(spec, c.dbPoolSize);
}

std::string Database::encodeEmbedding(const std::vector<float>& v)
{
    std::string out(v.size() * sizeof(float), '\0');
    std::memcpy(out.data(), v.data(), out.size());
    return out;
}

std::vector<float> Database::decodeEmbedding(const std::string& bytes)
{
    std::vector<float> v(bytes.size() / sizeof(float));
    std::memcpy(v.data(), bytes.data(), v.size() * sizeof(float));
    return v;
}

// ====================================================================== migrations
std::vector<std::string> Database::migrate(const std::string& migrationsDir)
{
    std::vector<fs::path> files;
    for (const auto& e : fs::directory_iterator(migrationsDir))
        if (e.is_regular_file() && e.path().extension() == ".sql") files.push_back(e.path());
    std::sort(files.begin(), files.end());

    auto c = pool_.acquire();
    c->exec("CREATE TABLE IF NOT EXISTS schema_migrations (version TEXT PRIMARY KEY, "
            "applied_at TIMESTAMPTZ NOT NULL DEFAULT now())");
    // Serialise concurrent start-ups (e.g. several replicas).
    c->exec("SELECT pg_advisory_lock(7342001)");
    std::vector<std::string> applied;
    try
    {
        for (const auto& f : files)
        {
            const std::string version = f.filename().string();
            auto done = c->exec("SELECT 1 FROM schema_migrations WHERE version = $1", {pg::Param::text(version)});
            if (done.rows() > 0) continue;
            std::ifstream in(f);
            std::stringstream ss;
            ss << in.rdbuf();
            pg::Transaction tx(*c);
            c->execScript(ss.str());
            c->exec("INSERT INTO schema_migrations (version) VALUES ($1)", {pg::Param::text(version)});
            tx.commit();
            applied.push_back(version);
            LOG_INFO("db", "applied migration " << version);
        }
    }
    catch (...)
    {
        c->exec("SELECT pg_advisory_unlock(7342001)");
        throw;
    }
    c->exec("SELECT pg_advisory_unlock(7342001)");
    return applied;
}

// ====================================================================== incremental state
std::unordered_map<std::string, FileState> Database::loadFileStates()
{
    auto c = pool_.acquire();
    auto r = c->exec("SELECT file_path, id, file_size, mtime_ns, content_hash FROM documents");
    std::unordered_map<std::string, FileState> out;
    out.reserve(static_cast<size_t>(r.rows()));
    for (int i = 0; i < r.rows(); ++i)
        out[r.str(i, 0)] = FileState{r.i64(i, 1), r.i64(i, 2), r.i64(i, 3), r.str(i, 4)};
    return out;
}

std::unordered_set<std::string> Database::loadExcludedPaths()
{
    auto c = pool_.acquire();
    auto r = c->exec("SELECT file_path FROM excluded_paths");
    std::unordered_set<std::string> out;
    for (int i = 0; i < r.rows(); ++i) out.insert(r.str(i, 0));
    return out;
}

void Database::unexcludePath(const std::string& path)
{
    auto c = pool_.acquire();
    c->exec("DELETE FROM excluded_paths WHERE file_path = $1", {pg::Param::text(path)});
}

std::optional<long long> Database::documentIdForPath(const std::string& path)
{
    auto c = pool_.acquire();
    auto r = c->exec("SELECT id FROM documents WHERE file_path = $1", {pg::Param::text(path)});
    if (r.rows() == 0) return std::nullopt;
    return r.i64(0, 0);
}

bool Database::ping()
{
    try
    {
        auto c = pool_.acquire();
        c->exec("SELECT 1");
        return true;
    }
    catch (const std::exception&)
    {
        return false;
    }
}

std::optional<std::string> Database::pathWithHash(const std::string& hash, const std::string& excludingPath)
{
    auto c = pool_.acquire();
    auto r = c->exec("SELECT file_path FROM documents WHERE content_hash = $1 AND file_path <> $2 LIMIT 1",
                     {pg::Param::text(hash), pg::Param::text(excludingPath)});
    if (r.rows() == 0) return std::nullopt;
    return r.str(0, 0);
}

long long Database::generation()
{
    auto c = pool_.acquire();
    auto r = c->exec("SELECT generation FROM index_state WHERE id = 1");
    return r.rows() ? r.i64(0, 0) : 0;
}

// ====================================================================== writer
BatchResult Database::applyBatch(const std::vector<WriteOp>& ops)
{
    BatchResult out;
    out.results.resize(ops.size());
    auto c = pool_.acquire();
    pg::Transaction tx(*c);

    std::unordered_map<std::string, std::string> hashesThisBatch; // hash -> path
    std::string copyRows;
    bool changed = false;

    for (size_t i = 0; i < ops.size(); ++i)
    {
        OpResult& res = out.results[i];
        if (const auto* up = std::get_if<UpsertOp>(&ops[i]))
        {
            auto existing = c->exec("SELECT id FROM documents WHERE file_path = $1 FOR UPDATE",
                                    {pg::Param::text(up->path)});
            const bool exists = existing.rows() > 0;
            const long long existingId = exists ? existing.i64(0, 0) : 0;

            // Duplicate content (by SHA-256) of another file: skip it. If this path used to
            // hold different content, its old version is removed.
            std::optional<std::string> dupOf;
            auto it = hashesThisBatch.find(up->contentHash);
            if (it != hashesThisBatch.end() && it->second != up->path) dupOf = it->second;
            if (!dupOf)
            {
                auto d = c->exec("SELECT file_path FROM documents WHERE content_hash = $1 AND file_path <> $2 LIMIT 1",
                                 {pg::Param::text(up->contentHash), pg::Param::text(up->path)});
                if (d.rows()) dupOf = d.str(0, 0);
            }
            if (dupOf)
            {
                res.outcome = OpResult::Outcome::Duplicate;
                res.duplicateOf = *dupOf;
                if (exists)
                {
                    res.removedChunkIds = chunkIdsOf(*c, existingId);
                    c->exec("DELETE FROM documents WHERE id = $1", {pg::Param::int64(existingId)});
                    changed = true;
                }
                continue;
            }
            hashesThisBatch[up->contentHash] = up->path;

            const std::vector<pg::Param> meta = {
                pg::Param::text(up->path),         pg::Param::text(up->meta.title),
                pg::Param::text(up->meta.fileType), pg::Param::text(up->meta.author),
                pg::Param::text(up->meta.category), pg::Param::textArray(normalisedTags(up->meta.tags)),
                pg::Param::int64(up->size),         pg::Param::int64(up->mtimeNs),
                pg::Param::text(up->contentHash),   pg::Param::int64(static_cast<long long>(up->chunks.size()))};
            if (exists)
            {
                res.outcome = OpResult::Outcome::Updated;
                res.documentId = existingId;
                res.removedChunkIds = chunkIdsOf(*c, existingId);
                c->exec("DELETE FROM chunks WHERE document_id = $1", {pg::Param::int64(existingId)});
                c->exec("UPDATE documents SET title = $2, file_type = $3, author = $4, category = $5, tags = $6, "
                        "file_size = $7, mtime_ns = $8, modified_at = to_timestamp($8::bigint / 1e9), "
                        "content_hash = $9, chunk_count = $10, indexed_at = now() WHERE file_path = $1",
                        meta);
            }
            else
            {
                res.outcome = OpResult::Outcome::Inserted;
                auto ins = c->exec(
                    "INSERT INTO documents (file_path, title, file_type, author, category, tags, file_size, mtime_ns, "
                    "modified_at, content_hash, chunk_count) VALUES ($1, $2, $3, $4, $5, $6, $7, $8, "
                    "to_timestamp($8::bigint / 1e9), $9, $10) RETURNING id",
                    meta);
                res.documentId = ins.i64(0, 0);
            }

            // Pre-allocate chunk ids so the rows can be bulk-loaded with COPY.
            if (!up->chunks.empty())
            {
                auto ids = c->exec("SELECT nextval(pg_get_serial_sequence('chunks', 'id')) "
                                   "FROM generate_series(1, $1::int)",
                                   {pg::Param::int64(static_cast<long long>(up->chunks.size()))});
                for (size_t k = 0; k < up->chunks.size(); ++k)
                {
                    const long long id = ids.i64(static_cast<int>(k), 0);
                    const ChunkData& ch = up->chunks[k];
                    res.newChunkIds.push_back(id);
                    copyRows += std::to_string(id) + '\t' + std::to_string(res.documentId) + '\t' +
                                std::to_string(ch.index) + '\t';
                    pg::Connection::appendCopyText(copyRows, ch.text);
                    copyRows += '\t' + std::to_string(ch.tokenCount) + '\t';
                    pg::Connection::appendCopyBytea(copyRows, encodeEmbedding(ch.embedding));
                    copyRows += '\n';
                }
            }
            changed = true;
        }
        else if (const auto* touch = std::get_if<TouchOp>(&ops[i]))
        {
            auto r = c->exec("UPDATE documents SET file_size = $2, mtime_ns = $3, "
                             "modified_at = to_timestamp($3::bigint / 1e9), title = $4, author = $5, category = $6, "
                             "tags = $7 WHERE file_path = $1 RETURNING id",
                             {pg::Param::text(touch->path), pg::Param::int64(touch->size),
                              pg::Param::int64(touch->mtimeNs), pg::Param::text(touch->meta.title),
                              pg::Param::text(touch->meta.author), pg::Param::text(touch->meta.category),
                              pg::Param::textArray(normalisedTags(touch->meta.tags))});
            res.outcome = r.rows() ? OpResult::Outcome::Touched : OpResult::Outcome::Missing;
            if (r.rows()) res.documentId = r.i64(0, 0);
        }
        else if (const auto* del = std::get_if<DeleteOp>(&ops[i]))
        {
            auto r = c->exec("SELECT id FROM documents WHERE file_path = $1 FOR UPDATE", {pg::Param::text(del->path)});
            if (!r.rows())
            {
                res.outcome = OpResult::Outcome::Missing;
                continue;
            }
            res.documentId = r.i64(0, 0);
            res.removedChunkIds = chunkIdsOf(*c, res.documentId);
            c->exec("DELETE FROM documents WHERE id = $1", {pg::Param::int64(res.documentId)});
            res.outcome = OpResult::Outcome::Deleted;
            changed = true;
        }
    }

    if (!copyRows.empty())
        c->copyIn("COPY chunks (id, document_id, chunk_index, content, token_count, embedding) FROM STDIN", copyRows);

    auto gen = changed ? c->exec("UPDATE index_state SET generation = generation + 1 WHERE id = 1 RETURNING generation")
                       : c->exec("SELECT generation FROM index_state WHERE id = 1");
    out.generation = gen.i64(0, 0);
    tx.commit();
    return out;
}

std::optional<Database::DeletedDocument> Database::deleteDocument(long long documentId)
{
    auto c = pool_.acquire();
    pg::Transaction tx(*c);
    auto r = c->exec("SELECT file_path FROM documents WHERE id = $1 FOR UPDATE", {pg::Param::int64(documentId)});
    if (!r.rows()) return std::nullopt;
    DeletedDocument d;
    d.path = r.str(0, 0);
    d.chunkIds = chunkIdsOf(*c, documentId);
    c->exec("DELETE FROM documents WHERE id = $1", {pg::Param::int64(documentId)});
    c->exec("INSERT INTO excluded_paths (file_path) VALUES ($1) ON CONFLICT (file_path) DO NOTHING",
            {pg::Param::text(d.path)});
    d.generation = c->exec("UPDATE index_state SET generation = generation + 1 WHERE id = 1 RETURNING generation")
                       .i64(0, 0);
    tx.commit();
    return d;
}

// ====================================================================== rebuild
void Database::forEachEmbedding(int dimension,
                                const std::function<void(long long, long long, const float*)>& fn)
{
    auto c = pool_.acquire();
    pg::Transaction tx(*c);
    c->exec("DECLARE emb_cur NO SCROLL CURSOR FOR SELECT id, document_id, embedding FROM chunks ORDER BY id");
    const size_t expected = static_cast<size_t>(dimension) * sizeof(float);
    std::vector<float> buf(static_cast<size_t>(dimension));
    for (;;)
    {
        auto r = c->exec("FETCH 2000 FROM emb_cur", {}, /*binaryResult=*/true);
        if (r.rows() == 0) break;
        for (int i = 0; i < r.rows(); ++i)
        {
            const std::string idRaw = r.bytes(i, 0), docRaw = r.bytes(i, 1), emb = r.bytes(i, 2);
            if (emb.size() != expected)
                throw std::runtime_error("chunk embedding has wrong size (" + std::to_string(emb.size()) +
                                         " bytes, expected " + std::to_string(expected) + ")");
            std::memcpy(buf.data(), emb.data(), expected);
            fn(readBigEndianI64(idRaw.data()), readBigEndianI64(docRaw.data()), buf.data());
        }
    }
    c->exec("CLOSE emb_cur");
    tx.commit();
}

long long Database::chunkCount()
{
    auto c = pool_.acquire();
    return c->exec("SELECT count(*) FROM chunks").i64(0, 0);
}

long long Database::documentCount()
{
    auto c = pool_.acquire();
    return c->exec("SELECT count(*) FROM documents").i64(0, 0);
}

// ====================================================================== search support
long long Database::countFilteredChunks(const MetadataFilter& f)
{
    std::vector<pg::Param> p;
    const std::string where = filterSql(f, p);
    auto c = pool_.acquire();
    return c->exec("SELECT COALESCE(sum(d.chunk_count), 0) FROM documents d WHERE true" + where, p).i64(0, 0);
}

std::vector<long long> Database::filteredChunkIds(const MetadataFilter& f)
{
    std::vector<pg::Param> p;
    const std::string where = filterSql(f, p);
    auto c = pool_.acquire();
    auto r = c->exec("SELECT ch.id FROM chunks ch JOIN documents d ON d.id = ch.document_id WHERE true" + where, p);
    std::vector<long long> ids;
    ids.reserve(static_cast<size_t>(r.rows()));
    for (int i = 0; i < r.rows(); ++i) ids.push_back(r.i64(i, 0));
    return ids;
}

std::unordered_set<long long> Database::filteredDocumentIds(const MetadataFilter& f)
{
    std::vector<pg::Param> p;
    const std::string where = filterSql(f, p);
    auto c = pool_.acquire();
    auto r = c->exec("SELECT d.id FROM documents d WHERE true" + where, p);
    std::unordered_set<long long> ids;
    for (int i = 0; i < r.rows(); ++i) ids.insert(r.i64(i, 0));
    return ids;
}

std::vector<KeywordHit> Database::keywordSearch(const std::string& query, const MetadataFilter& f, int limit)
{
    // OR-semantics over the stemmed query terms (plainto_tsquery would AND them, which
    // returns nothing for most natural-language questions). Ranked with ts_rank
    // (term frequency, normalised by document length: flag 1). This is PostgreSQL's
    // ranking, not textbook BM25 (no IDF). ts_rank_cd was measured at 4.4 s vs 0.17 s
    // for a 120-term query over 13k chunks, so it is not used.
    std::vector<pg::Param> p = {pg::Param::text(query)};
    const std::string where = filterSql(f, p);
    p.push_back(pg::Param::int64(limit));
    const std::string limitParam = "$" + std::to_string(p.size());
    auto c = pool_.acquire();
    auto r = c->exec(
        "WITH q AS (SELECT NULLIF(replace(plainto_tsquery('english', $1)::text, ' & ', ' | '), '')::tsquery AS query) "
        "SELECT ch.id, ch.document_id, ts_rank(ch.tsv, q.query, 1) AS rank "
        "FROM q, chunks ch JOIN documents d ON d.id = ch.document_id "
        "WHERE q.query IS NOT NULL AND ch.tsv @@ q.query" +
            where + " ORDER BY rank DESC, ch.id LIMIT " + limitParam,
        p);
    std::vector<KeywordHit> hits;
    hits.reserve(static_cast<size_t>(r.rows()));
    for (int i = 0; i < r.rows(); ++i)
        hits.push_back({r.i64(i, 0), r.i64(i, 1), static_cast<float>(r.f64(i, 2))});
    return hits;
}

std::unordered_map<long long, ChunkRow> Database::getChunks(const std::vector<long long>& ids)
{
    std::unordered_map<long long, ChunkRow> out;
    if (ids.empty()) return out;
    auto c = pool_.acquire();
    auto r = c->exec("SELECT id, document_id, chunk_index, content FROM chunks WHERE id = ANY($1::bigint[])",
                     {pg::Param::int64Array(ids)});
    for (int i = 0; i < r.rows(); ++i)
        out[r.i64(i, 0)] = ChunkRow{r.i64(i, 0), r.i64(i, 1), static_cast<int>(r.i64(i, 2)), r.str(i, 3)};
    return out;
}

std::unordered_map<long long, ChunkRow> Database::firstChunks(const std::vector<long long>& documentIds)
{
    std::unordered_map<long long, ChunkRow> out;
    if (documentIds.empty()) return out;
    auto c = pool_.acquire();
    auto r = c->exec("SELECT id, document_id, chunk_index, content FROM chunks "
                     "WHERE document_id = ANY($1::bigint[]) AND chunk_index = 0",
                     {pg::Param::int64Array(documentIds)});
    for (int i = 0; i < r.rows(); ++i)
        out[r.i64(i, 1)] = ChunkRow{r.i64(i, 0), r.i64(i, 1), static_cast<int>(r.i64(i, 2)), r.str(i, 3)};
    return out;
}

std::unordered_map<long long, DocumentRecord> Database::getDocuments(const std::vector<long long>& ids)
{
    std::unordered_map<long long, DocumentRecord> out;
    if (ids.empty()) return out;
    auto c = pool_.acquire();
    auto r = c->exec(std::string("SELECT ") + kDocColumns + " FROM documents d WHERE d.id = ANY($1::bigint[])",
                     {pg::Param::int64Array(ids)});
    for (int i = 0; i < r.rows(); ++i)
    {
        DocumentRecord d = readDoc(r, i);
        out[d.id] = std::move(d);
    }
    return out;
}

std::vector<DocumentRecord> Database::listDocuments(const MetadataFilter& f, int limit, int offset, long long* total)
{
    std::vector<pg::Param> p;
    const std::string where = filterSql(f, p);
    p.push_back(pg::Param::int64(limit));
    const std::string lim = "$" + std::to_string(p.size());
    p.push_back(pg::Param::int64(offset));
    const std::string off = "$" + std::to_string(p.size());
    auto c = pool_.acquire();
    auto r = c->exec(std::string("SELECT ") + kDocColumns + ", count(*) OVER () FROM documents d WHERE true" + where +
                         " ORDER BY d.modified_at DESC, d.id DESC LIMIT " + lim + " OFFSET " + off,
                     p);
    std::vector<DocumentRecord> docs;
    for (int i = 0; i < r.rows(); ++i) docs.push_back(readDoc(r, i));
    if (total)
    {
        if (r.rows() > 0)
        {
            *total = r.i64(0, 13);
        }
        else
        {
            std::vector<pg::Param> p2;
            const std::string w2 = filterSql(f, p2);
            *total = c->exec("SELECT count(*) FROM documents d WHERE true" + w2, p2).i64(0, 0);
        }
    }
    return docs;
}

std::optional<DocumentRecord> Database::getDocument(long long id)
{
    auto docs = getDocuments({id});
    auto it = docs.find(id);
    if (it == docs.end()) return std::nullopt;
    return it->second;
}

// ====================================================================== autocomplete sources
std::vector<std::string> Database::allTitles()
{
    auto c = pool_.acquire();
    auto r = c->exec("SELECT title FROM documents");
    std::vector<std::string> out;
    for (int i = 0; i < r.rows(); ++i) out.push_back(r.str(i, 0));
    return out;
}

void Database::forEachChunkText(const std::function<void(const std::string&)>& fn)
{
    auto c = pool_.acquire();
    pg::Transaction tx(*c);
    c->exec("DECLARE txt_cur NO SCROLL CURSOR FOR SELECT content FROM chunks");
    for (;;)
    {
        auto r = c->exec("FETCH 5000 FROM txt_cur");
        if (r.rows() == 0) break;
        for (int i = 0; i < r.rows(); ++i) fn(r.str(i, 0));
    }
    c->exec("CLOSE txt_cur");
    tx.commit();
}

// ====================================================================== history
void Database::saveSearch(const std::string& query, int resultCount, double latencyMs)
{
    auto c = pool_.acquire();
    c->exec("INSERT INTO search_history (query, result_count, latency_ms) VALUES ($1, $2, $3)",
            {pg::Param::text(query), pg::Param::int64(resultCount), pg::Param::text(std::to_string(latencyMs))});
}

std::vector<HistoryEntry> Database::history(int limit, int offset, long long* total)
{
    auto c = pool_.acquire();
    auto r = c->exec("SELECT query, to_char(searched_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), result_count, "
                     "COALESCE(latency_ms, -1) FROM search_history ORDER BY searched_at DESC, id DESC "
                     "LIMIT $1 OFFSET $2",
                     {pg::Param::int64(limit), pg::Param::int64(offset)});
    std::vector<HistoryEntry> out;
    for (int i = 0; i < r.rows(); ++i)
        out.push_back({r.str(i, 0), r.str(i, 1), static_cast<int>(r.i64(i, 2)), r.f64(i, 3)});
    if (total) *total = c->exec("SELECT count(*) FROM search_history").i64(0, 0);
    return out;
}

std::pair<long long, double> Database::searchStats()
{
    auto c = pool_.acquire();
    auto r = c->exec("SELECT count(*), COALESCE(avg(result_count), 0) FROM search_history");
    return {r.i64(0, 0), r.f64(0, 1)};
}
