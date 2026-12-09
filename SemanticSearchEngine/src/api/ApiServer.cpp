#include "api/ApiServer.h"

#include <crow.h>
#include <crow/multipart.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <set>
#include <stdexcept>

#include "app/Application.h"
#include "indexing/Metadata.h"
#include "indexing/Scanner.h"
#include "metrics/Metrics.h"
#include "monitor/FileWatcher.h"
#include "search/QueryParser.h"
#include "util/Log.h"
#include "util/Sha256.h"
#include "util/Text.h"

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace
{
// An error with an HTTP status, rendered as {"error":{"code","message"}}.
struct ApiError : std::runtime_error
{
    ApiError(int status, std::string code, const std::string& message)
        : std::runtime_error(message), status(status), code(std::move(code))
    {
    }
    int status;
    std::string code;
};

crow::response jsonResponse(int status, const json& body)
{
    crow::response r(status);
    r.set_header("Content-Type", "application/json");
    r.body = body.dump();
    return r;
}

crow::response errorResponse(int status, const std::string& code, const std::string& message)
{
    return jsonResponse(status, json{{"error", {{"code", code}, {"message", message}}}});
}

// Runs a handler and maps exceptions to JSON error responses.
template <typename F>
crow::response guarded(const char* route, F&& f)
{
    try
    {
        return f();
    }
    catch (const ApiError& e)
    {
        return errorResponse(e.status, e.code, e.what());
    }
    catch (const std::invalid_argument& e)
    {
        return errorResponse(400, "bad_request", e.what());
    }
    catch (const pg::Error& e)
    {
        LOG_ERROR("api", route << ": database error: " << e.what());
        return errorResponse(503, "database_unavailable", "database error");
    }
    catch (const std::exception& e)
    {
        LOG_ERROR("api", route << ": " << e.what());
        return errorResponse(500, "internal_error", "internal server error");
    }
}

constexpr std::size_t kMaxQueryChars = 8192; // the model reads at most 256 tokens anyway

// Query-string parameter, or for POST requests with a JSON object body, the field
// of that name (strings, numbers and booleans accepted).
std::optional<std::string> param(const crow::request& req, const char* name)
{
    if (const char* v = req.url_params.get(name)) return std::string(v);
    if (req.method != crow::HTTPMethod::POST || req.body.empty() ||
        !text::startsWithIgnoreCase(req.get_header_value("Content-Type"), "application/json"))
        return std::nullopt;
    const json body = json::parse(req.body, nullptr, /*allow_exceptions=*/false);
    if (body.is_discarded() || !body.is_object())
        throw ApiError(400, "invalid_json", "request body must be a JSON object");
    const auto it = body.find(name);
    if (it == body.end() || it->is_null()) return std::nullopt;
    if (it->is_string()) return it->get<std::string>();
    if (it->is_boolean()) return std::string(it->get<bool>() ? "true" : "false");
    if (it->is_number_integer()) return std::to_string(it->get<long long>());
    throw ApiError(400, "invalid_parameter", std::string(name) + " has an unsupported JSON type");
}

int intParam(const crow::request& req, const char* name, int def, int min, int max)
{
    const auto v = param(req, name);
    if (!v) return def;
    try
    {
        size_t used = 0;
        const long long n = std::stoll(*v, &used);
        if (used != v->size()) throw std::invalid_argument("");
        if (n < min || n > max) throw std::out_of_range("");
        return static_cast<int>(n);
    }
    catch (const std::exception&)
    {
        throw ApiError(400, "invalid_parameter",
                       std::string(name) + " must be an integer between " + std::to_string(min) + " and " +
                           std::to_string(max));
    }
}

bool boolParam(const crow::request& req, const char* name)
{
    const auto v = param(req, name);
    if (!v) return false;
    const std::string l = text::toLower(*v);
    if (l == "1" || l == "true" || l == "yes") return true;
    if (l == "0" || l == "false" || l == "no" || l.empty()) return false;
    throw ApiError(400, "invalid_parameter", std::string(name) + " must be true or false");
}

std::string joinTags(const std::vector<std::string>& tags)
{
    std::string out;
    for (const auto& t : tags) out += (out.empty() ? "" : ",") + t;
    return out;
}

// "2026-01-31T12:00:00Z" -> "2026-01-31 12:00:00" (the format the frontend displays)
std::string displayTime(std::string iso)
{
    if (iso.size() >= 19 && iso[10] == 'T') iso[10] = ' ';
    if (!iso.empty() && iso.back() == 'Z') iso.pop_back();
    return iso;
}

json documentJson(const DocumentRecord& d)
{
    return json{{"id", d.id},
                {"title", d.title},
                {"filePath", d.filePath},
                {"fileType", d.fileType},
                {"author", d.author},
                {"category", d.category},
                {"tags", joinTags(d.tags)}, // comma-separated, as before
                {"tagList", d.tags},
                {"fileSize", d.fileSize},
                {"createdAt", displayTime(d.indexedAt)},
                {"indexedAt", d.indexedAt},
                {"modifiedAt", d.modifiedAt},
                {"chunkCount", d.chunkCount},
                {"contentHash", d.contentHash}};
}

json cacheJson(const CacheStats& c)
{
    return json{{"hits", c.hits},
                {"misses", c.misses},
                {"hitRate", c.hitRate()},
                {"size", c.size},
                {"capacity", c.capacity},
                {"evictions", c.evictions},
                {"expired", c.expired},
                {"invalidations", c.invalidations},
                {"staleRejected", c.staleRejected}};
}

json runReportJson(const IndexRunReport& r)
{
    const PipelineStats& s = r.stats;
    json failures = json::array();
    for (const auto& [path, reason] : s.failures)
    {
        if (failures.size() >= 100) break; // full list is in the server log
        failures.push_back({{"path", path}, {"reason", reason}});
    }
    return json{{"trigger", r.trigger},
                {"full", r.full},
                {"startedAt", r.startedAt},
                {"seconds", s.seconds},
                {"scanned", r.scanned},
                {"unchanged", r.unchanged},
                {"excluded", r.excluded},
                {"knownFailures", r.knownFailures},
                {"unsupported", r.unsupported},
                {"inserted", s.inserted},
                {"updated", s.updated},
                {"touched", s.touched},
                {"deleted", s.deleted},
                {"duplicates", s.duplicates},
                {"failed", s.failed},
                {"chunksAdded", s.chunksAdded},
                {"chunksRemoved", s.chunksRemoved},
                {"compacted", r.compacted},
                {"cancelled", s.cancelled},
                {"failures", failures},
                {"error", r.error}};
}

// Filters may come as query parameters (author=, category=, tag=, type=) or inline
// in q ("author:alice type:pdf"); explicit parameters win.
SearchRequest buildSearchRequest(const crow::request& req, int maxLimit)
{
    const auto q = param(req, "q");
    SearchRequest r;
    if (q)
    {
        if (q->size() > kMaxQueryChars)
            throw ApiError(400, "query_too_long",
                           "q must be at most " + std::to_string(kMaxQueryChars) + " characters");
        const SearchQuery parsed = QueryParser().parse(*q);
        r.query = parsed.semanticQuery;
        r.filter.author = parsed.author;
        r.filter.category = parsed.category;
        r.filter.tag = parsed.tag;
        r.filter.fileType = parsed.fileType;
    }
    if (auto v = param(req, "author")) r.filter.author = *v;
    if (auto v = param(req, "category")) r.filter.category = *v;
    if (auto v = param(req, "tag")) r.filter.tag = *v;
    if (auto v = param(req, "type")) r.filter.fileType = *v;
    if (text::trim(r.query).empty() && r.filter.empty())
        throw ApiError(400, "missing_query", "Query parameter 'q' is required");
    r.limit = intParam(req, "limit", 10, 1, maxLimit);
    r.offset = intParam(req, "offset", 0, 0, 100000);
    if (auto m = param(req, "mode")) r.mode = parseSearchMode(*m);
    r.useCache = !boolParam(req, "nocache");
    return r;
}

// Upload file names: base name only, no hidden files, supported extension.
std::string safeFileName(const std::string& raw, const ParserRegistry& registry)
{
    std::string name = raw;
    const auto slash = name.find_last_of("/\\");
    if (slash != std::string::npos) name = name.substr(slash + 1);
    name = text::trim(name);
    if (name.empty() || name[0] == '.' || name.size() > 200)
        throw ApiError(400, "invalid_filename", "invalid file name: " + raw);
    for (unsigned char c : name)
        if (c < 0x20 || c == 0x7f) throw ApiError(400, "invalid_filename", "invalid file name: " + raw);
    if (isSidecarPath(name) || !registry.isSupported(name))
        throw ApiError(415, "unsupported_type", "Unsupported file type.");
    return name;
}
} // namespace

// Runs around every request:
//  - rejects bodies larger than MAX_REQUEST_BYTES. Crow reads the whole body before
//    middleware runs, so this bounds what handlers process, not what is received;
//    the nginx proxy enforces the transport limit (client_max_body_size) in Docker.
//  - records latency and status per route for /metrics,
//  - adds the CORS header.
struct ServerMiddleware
{
    long long maxBytes = 0;
    std::string corsOrigin;
    Metrics* metrics = nullptr;

    struct context
    {
        std::chrono::steady_clock::time_point start;
    };
    void before_handle(crow::request& req, crow::response& res, context& ctx)
    {
        ctx.start = std::chrono::steady_clock::now();
        if (maxBytes > 0 && static_cast<long long>(req.body.size()) > maxBytes)
        {
            res =
                errorResponse(413, "payload_too_large", "request body exceeds " + std::to_string(maxBytes) + " bytes");
            res.end();
        }
    }
    void after_handle(crow::request& req, crow::response& res, context& ctx)
    {
        if (!corsOrigin.empty()) res.set_header("Access-Control-Allow-Origin", corsOrigin);
        if (!metrics) return;
        const double ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ctx.start).count();
        static const std::set<std::string> known = {"",      "health",  "search",  "documents",   "history",
                                                    "stats", "reindex", "metrics", "autocomplete"};
        const std::string path = req.url.substr(0, req.url.find('?'));
        const std::string first = path.size() > 1 ? path.substr(1, path.find('/', 1) - 1) : "";
        const std::string route =
            known.count(first) ? Metrics::routeLabel(crow::method_name(req.method), path) : "unmatched";
        metrics->record(route, res.code, ms);
    }
};

struct ApiServer::Impl
{
    Application& app;
    FileWatcher* watcher;
    crow::App<ServerMiddleware> crow;
    Metrics metrics;

    Impl(Application& a, FileWatcher* w) : app(a), watcher(w) {}

    void routes();
    crow::response upload(const crow::request& req);
};

ApiServer::ApiServer(Application& app, FileWatcher* watcher) : impl_(std::make_unique<Impl>(app, watcher))
{
    auto& mw = impl_->crow.get_middleware<ServerMiddleware>();
    mw.maxBytes = app.config().maxRequestBytes;
    mw.corsOrigin = app.config().corsOrigin;
    mw.metrics = &impl_->metrics;
    impl_->routes();
}

ApiServer::~ApiServer() { stop(); }

void ApiServer::run(int port, int threads)
{
    impl_->crow.loglevel(crow::LogLevel::Warning);
    auto& c = impl_->crow.port(static_cast<uint16_t>(port));
    if (threads > 0)
        c.concurrency(static_cast<uint16_t>(threads));
    else
        c.multithreaded();
    LOG_INFO("api", "listening on http://0.0.0.0:" << port);
    c.run();
}

void ApiServer::stop() { impl_->crow.stop(); }

void ApiServer::Impl::routes()
{
    CROW_ROUTE(crow, "/")
    (
        []
        {
            return jsonResponse(
                200,
                json{{"message", "Semantic Search Engine API"},
                     {"version", "2.0.0"},
                     {"endpoints",
                      {"GET /", "GET /health",
                       "GET /search?q=&mode=&limit=&offset=&nocache=", "POST /search {json with the same fields}",
                       "GET /documents?limit=&offset=", "POST /documents (multipart upload)", "GET /documents/<id>",
                       "DELETE /documents/<id>", "GET /history", "GET /stats", "POST /reindex?full=", "GET /reindex",
                       "GET /autocomplete?q=&limit=", "GET /metrics[?format=json]"}}});
        });

    CROW_ROUTE(crow, "/health")
    (
        [this]
        {
            return guarded("/health",
                           [&]
                           {
                               const bool dbOk = app.db().ping();
                               const auto st = app.indexer().status();
                               json body{{"status", dbOk ? "OK" : "DEGRADED"},
                                         {"database", dbOk ? "Connected" : "Disconnected"},
                                         {"faiss", "Loaded"},
                                         {"vectors", app.index().size()},
                                         {"indexingStatus", st.running ? "Indexing" : (st.queued ? "Queued" : "Idle")},
                                         {"watcher", watcher ? watcher->activeMode() : "off"}};
                               if (dbOk) body["indexedDocuments"] = app.db().documentCount();
                               return jsonResponse(dbOk ? 200 : 503, body);
                           });
        });

    // GET with query parameters, or POST with the same fields in a JSON body (long queries).
    CROW_ROUTE(crow, "/search")
        .methods(crow::HTTPMethod::GET, crow::HTTPMethod::POST)(
            [this](const crow::request& req)
            {
                return guarded(
                    "/search",
                    [&]
                    {
                        const auto t0 = std::chrono::steady_clock::now();
                        const SearchRequest sr = buildSearchRequest(req, app.config().maxResultsLimit);
                        const SearchResponse res = app.search().search(sr);
                        const double ms =
                            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();

                        json arr = json::array();
                        for (const auto& h : res.hits)
                        {
                            arr.push_back({{"documentId", h.document.id},
                                           {"title", h.document.title},
                                           {"filePath", h.document.filePath},
                                           {"fileType", h.document.fileType},
                                           {"author", h.document.author},
                                           {"category", h.document.category},
                                           {"tags", h.document.tags},
                                           {"similarity", h.similarity},
                                           {"score", h.score},
                                           {"keywordScore", h.keywordScore},
                                           {"semanticRank", h.semanticRank},
                                           {"keywordRank", h.keywordRank},
                                           {"chunkIndex", h.chunkIndex},
                                           {"snippet", h.snippet}});
                        }
                        try
                        {
                            app.db().saveSearch(param(req, "q").value_or(""), static_cast<int>(res.hits.size()), ms);
                        }
                        catch (const std::exception& e)
                        {
                            LOG_WARN("api", "could not record search history: " << e.what());
                        }
                        auto r = jsonResponse(200, arr);
                        r.set_header("X-Total-Count", std::to_string(res.total));
                        r.set_header("X-Search-Strategy", res.strategy);
                        r.set_header("X-Cache", res.cached ? "HIT" : "MISS");
                        return r;
                    });
            });

    CROW_ROUTE(crow, "/documents")
        .methods(crow::HTTPMethod::GET)(
            [this](const crow::request& req)
            {
                return guarded("/documents",
                               [&]
                               {
                                   MetadataFilter f;
                                   if (auto v = param(req, "author")) f.author = *v;
                                   if (auto v = param(req, "category")) f.category = *v;
                                   if (auto v = param(req, "tag")) f.tag = *v;
                                   if (auto v = param(req, "type")) f.fileType = *v;
                                   long long total = 0;
                                   const auto docs =
                                       app.db().listDocuments(f, intParam(req, "limit", 100, 1, 1000),
                                                              intParam(req, "offset", 0, 0, 10000000), &total);
                                   json arr = json::array();
                                   for (const auto& d : docs) arr.push_back(documentJson(d));
                                   auto r = jsonResponse(200, arr);
                                   r.set_header("X-Total-Count", std::to_string(total));
                                   return r;
                               });
            });

    CROW_ROUTE(crow, "/documents")
        .methods(crow::HTTPMethod::POST)([this](const crow::request& req)
                                         { return guarded("POST /documents", [&] { return upload(req); }); });

    CROW_ROUTE(crow, "/documents/<int>")
        .methods(crow::HTTPMethod::GET)(
            [this](long long id)
            {
                return guarded("/documents/<id>",
                               [&]
                               {
                                   auto d = app.db().getDocument(id);
                                   if (!d)
                                       throw ApiError(404, "not_found",
                                                      "Document with ID " + std::to_string(id) + " not found");
                                   return jsonResponse(200, documentJson(*d));
                               });
            });

    CROW_ROUTE(crow, "/documents/<int>")
        .methods(crow::HTTPMethod::DELETE)(
            [this](long long id)
            {
                return guarded("DELETE /documents/<id>",
                               [&]
                               {
                                   auto deleted = app.indexer().deleteDocument(id);
                                   if (!deleted)
                                       throw ApiError(404, "not_found",
                                                      "Document with ID " + std::to_string(id) + " not found");
                                   return jsonResponse(
                                       200, json{{"deleted", id},
                                                 {"filePath", deleted->path},
                                                 {"chunksRemoved", deleted->chunkIds.size()},
                                                 {"note", "the file stays on disk but is excluded from future scans"}});
                               });
            });

    CROW_ROUTE(crow, "/history")
    (
        [this](const crow::request& req)
        {
            return guarded("/history",
                           [&]
                           {
                               long long total = 0;
                               const auto entries = app.db().history(intParam(req, "limit", 100, 1, 1000),
                                                                     intParam(req, "offset", 0, 0, 10000000), &total);
                               json arr = json::array();
                               for (const auto& e : entries)
                                   arr.push_back({{"query", e.query},
                                                  {"searchedAt", displayTime(e.searchedAt)},
                                                  {"resultCount", e.resultCount},
                                                  {"latencyMs", e.latencyMs}});
                               auto r = jsonResponse(200, arr);
                               r.set_header("X-Total-Count", std::to_string(total));
                               return r;
                           });
        });

    CROW_ROUTE(crow, "/stats")
    (
        [this]
        {
            return guarded("/stats",
                           [&]
                           {
                               const auto [queries, avg] = app.db().searchStats();
                               const auto st = app.indexer().status();
                               json body{{"totalDocuments", app.db().documentCount()},
                                         {"totalChunks", app.db().chunkCount()},
                                         {"totalQueries", queries},
                                         {"averageResultCount", avg},
                                         {"vectorIndex", app.index().describe()},
                                         {"vectors", app.index().size()},
                                         {"indexRuns", st.runs},
                                         {"resultCache", cacheJson(app.search().resultCacheStats())},
                                         {"embeddingCache", cacheJson(app.search().embeddingCacheStats())}};
                               if (st.last) body["lastIndexRun"] = runReportJson(*st.last);
                               return jsonResponse(200, body);
                           });
        });

    CROW_ROUTE(crow, "/reindex")
        .methods(crow::HTTPMethod::POST)(
            [this](const crow::request& req)
            {
                return guarded("POST /reindex",
                               [&]
                               {
                                   const bool full = boolParam(req, "full");
                                   const bool fresh = app.indexer().requestRescan(full, "manual");
                                   return jsonResponse(202, json{{"queued", true},
                                                                 {"mergedWithPending", !fresh},
                                                                 {"full", full},
                                                                 {"status", "/reindex"}});
                               });
            });

    CROW_ROUTE(crow, "/reindex")
        .methods(crow::HTTPMethod::GET)(
            [this]
            {
                return guarded("GET /reindex",
                               [&]
                               {
                                   const auto st = app.indexer().status();
                                   json body{{"running", st.running}, {"queued", st.queued}, {"runs", st.runs}};
                                   if (st.running) body["currentTrigger"] = st.currentTrigger;
                                   if (st.last) body["last"] = runReportJson(*st.last);
                                   return jsonResponse(200, body);
                               });
            });

    CROW_ROUTE(crow, "/autocomplete")
    (
        [this](const crow::request& req)
        {
            return guarded("/autocomplete",
                           [&]
                           {
                               const std::string q = param(req, "q").value_or("");
                               if (text::trim(q).empty())
                                   throw ApiError(400, "missing_query", "Query parameter 'q' is required");
                               if (q.size() > 200)
                                   throw ApiError(400, "query_too_long", "q must be at most 200 characters");
                               const int limit = intParam(req, "limit", 8, 1, static_cast<int>(Trie::kTopK));
                               json arr = json::array();
                               for (const auto& s : app.autocomplete().suggest(q, static_cast<size_t>(limit)))
                                   arr.push_back({{"text", s.text}, {"weight", s.weight}});
                               return jsonResponse(200, arr);
                           });
        });

    CROW_ROUTE(crow, "/metrics")
    (
        [this](const crow::request& req)
        {
            return guarded(
                "/metrics",
                [&]
                {
                    const auto rc = app.search().resultCacheStats();
                    const auto ec = app.search().embeddingCacheStats();
                    if (param(req, "format").value_or("") == "json")
                    {
                        json routes = json::array();
                        for (const auto& r : metrics.summary())
                        {
                            json statuses = json::object();
                            for (const auto& [code, n] : r.byStatus) statuses[std::to_string(code)] = n;
                            routes.push_back({{"route", r.route},
                                              {"count", r.count},
                                              {"errors", r.errors},
                                              {"meanMs", r.count ? r.sumMs / static_cast<double>(r.count) : 0.0},
                                              {"p50Ms", r.p50},
                                              {"p95Ms", r.p95},
                                              {"p99Ms", r.p99},
                                              {"maxMs", r.max},
                                              {"window", r.windowSize},
                                              {"byStatus", statuses}});
                        }
                        return jsonResponse(200, json{{"routes", routes},
                                                      {"resultCache", cacheJson(rc)},
                                                      {"embeddingCache", cacheJson(ec)}});
                    }
                    crow::response r(200);
                    r.set_header("Content-Type", "text/plain; version=0.0.4");
                    r.body =
                        metrics.prometheus({{"sse_result_cache_hit_rate", rc.hitRate()},
                                            {"sse_result_cache_hits", static_cast<double>(rc.hits)},
                                            {"sse_result_cache_misses", static_cast<double>(rc.misses)},
                                            {"sse_embedding_cache_hit_rate", ec.hitRate()},
                                            {"sse_vectors", static_cast<double>(app.index().size())},
                                            {"sse_index_tombstones", static_cast<double>(app.index().tombstones())}});
                    return r;
                });
        });

    CROW_CATCHALL_ROUTE(crow)
    (
        [](const crow::request& req, crow::response& res)
        {
            res = errorResponse(404, "not_found", "no route for " + req.url);
            res.end();
        });
}

crow::response ApiServer::Impl::upload(const crow::request& req)
{
    const std::string contentType = req.get_header_value("Content-Type");
    if (!text::startsWithIgnoreCase(contentType, "multipart/form-data"))
        throw ApiError(415, "unsupported_media_type", "expected multipart/form-data");
    crow::multipart::message msg(req);

    std::optional<std::string> author, category, tags;
    for (const auto& part : msg.parts)
    {
        const auto cd = part.get_header_object("Content-Disposition");
        if (cd.params.count("filename")) continue;
        const auto name = cd.params.find("name");
        if (name == cd.params.end()) continue;
        const std::string value = text::trim(part.body);
        if (value.empty()) continue;
        if (value.size() > 500) throw ApiError(400, "invalid_parameter", name->second + " is too long");
        if (name->second == "author")
            author = value;
        else if (name->second == "category")
            category = value;
        else if (name->second == "tags")
            tags = value;
    }

    const fs::path dir = fs::path(app.documentsRoot()) / "uploads";
    fs::create_directories(dir);
    json uploaded = json::array(), skipped = json::array(), failed = json::array();
    int files = 0;

    for (const auto& part : msg.parts)
    {
        const auto cd = part.get_header_object("Content-Disposition");
        const auto fn = cd.params.find("filename");
        if (fn == cd.params.end() || fn->second.empty()) continue;
        ++files;
        std::string name;
        try
        {
            name = safeFileName(fn->second, app.registry());
        }
        catch (const ApiError& e)
        {
            failed.push_back({{"filename", fn->second}, {"status", e.what()}});
            continue;
        }

        // Never overwrite a different file: pick "name-1.ext", "name-2.ext", ...
        const std::string hash = sha256::hex(part.body);
        fs::path dest = dir / name;
        for (int i = 1; fs::exists(dest); ++i)
        {
            std::ifstream existing(dest, std::ios::binary);
            const std::string bytes((std::istreambuf_iterator<char>(existing)), std::istreambuf_iterator<char>());
            if (sha256::hex(bytes) == hash) break; // same upload again: reuse
            dest =
                dir / (fs::path(name).stem().string() + "-" + std::to_string(i) + fs::path(name).extension().string());
        }
        const bool existed = fs::exists(dest);
        if (!existed)
        {
            const fs::path tmp = dest.string() + ".part";
            {
                std::ofstream out(tmp, std::ios::binary);
                out.write(part.body.data(), static_cast<std::streamsize>(part.body.size()));
                if (!out) throw std::runtime_error("failed to write " + tmp.string());
            }
            fs::rename(tmp, dest);
        }
        // Form metadata goes into a sidecar so later rescans keep it.
        if (author || category || tags)
        {
            json meta;
            if (author) meta["author"] = *author;
            if (category) meta["category"] = *category;
            if (tags)
            {
                json list = json::array();
                for (auto& t : text::split(*tags, ','))
                    if (!text::trim(t).empty()) list.push_back(text::trim(t));
                meta["tags"] = list;
            }
            std::ofstream(sidecarPathFor(dest.string())) << meta.dump(2);
        }

        const IndexRunReport rep = app.indexer().indexFiles({dest.string()}, "upload");
        const PipelineStats& s = rep.stats;
        auto removeUpload = [&]
        {
            if (existed) return;
            std::error_code ec;
            fs::remove(dest, ec);
            fs::remove(sidecarPathFor(dest.string()), ec);
        };
        if (!rep.error.empty())
        {
            removeUpload();
            failed.push_back({{"filename", name}, {"status", "indexing failed: " + rep.error}});
        }
        else if (s.failed > 0)
        {
            removeUpload();
            const std::string reason = s.failures.empty() ? "parse failed" : s.failures.front().second;
            failed.push_back({{"filename", name}, {"status", "Failed to parse document: " + reason}});
        }
        else if (s.duplicates > 0)
        {
            removeUpload();
            skipped.push_back({{"filename", name}, {"status", "duplicate (SHA-256 match)"}});
        }
        else
        {
            const auto id = app.db().documentIdForPath(normalizePath(dest.string()));
            const char* status = s.inserted ? "indexed" : (s.updated ? "updated" : "unchanged");
            uploaded.push_back(
                {{"filename", name}, {"documentId", id.value_or(0)}, {"status", status}, {"chunks", s.chunksAdded}});
        }
    }
    if (files == 0) throw ApiError(400, "no_files", "no file parts in the upload");

    return jsonResponse(200, json{{"status", failed.empty() ? "success" : (uploaded.empty() ? "failed" : "partial")},
                                  {"uploaded", uploaded},
                                  {"skipped", skipped},
                                  {"failed", failed}});
}
