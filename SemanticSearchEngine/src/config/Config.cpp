#include "config/Config.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace fs = std::filesystem;

namespace
{
std::string trim(const std::string& s)
{
    const auto b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    const auto e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

const char* env(const char* name)
{
    const char* v = std::getenv(name);
    return (v && *v) ? v : nullptr;
}

void readString(const char* name, std::string& out)
{
    if (const char* v = env(name)) out = v;
}

template <typename T>
void readNumber(const char* name, T& out)
{
    const char* v = env(name);
    if (!v) return;
    try
    {
        std::size_t pos = 0;
        long long parsed = std::stoll(v, &pos);
        if (pos != std::string(v).size()) throw std::invalid_argument("trailing characters");
        out = static_cast<T>(parsed);
    }
    catch (const std::exception&)
    {
        throw std::invalid_argument(std::string("Environment variable ") + name + " must be an integer, got '" + v +
                                    "'");
    }
}

// Finds a .env file: $ENV_FILE, then ./.env, ../.env, ../../.env
std::string findDotEnv()
{
    if (const char* p = env("ENV_FILE")) return p;
    fs::path dir = fs::current_path();
    for (int i = 0; i < 3; ++i)
    {
        fs::path candidate = dir / ".env";
        std::error_code ec;
        if (fs::is_regular_file(candidate, ec)) return candidate.string();
        if (!dir.has_parent_path() || dir.parent_path() == dir) break;
        dir = dir.parent_path();
    }
    return "";
}

// SemanticSearchEngine root = directory containing sql/migrations or models/vocab.txt.
std::string detectHome()
{
    if (const char* p = env("SSE_HOME")) return p;
    fs::path dir = fs::current_path();
    for (int i = 0; i < 3; ++i)
    {
        std::error_code ec;
        auto isHome = [&ec](const fs::path& d)
        {
            return fs::is_directory(d / "sql" / "migrations", ec) ||
                   fs::is_regular_file(d / "models" / "vocab.txt", ec);
        };
        if (isHome(dir)) return dir.string();
        if (isHome(dir / "SemanticSearchEngine")) return (dir / "SemanticSearchEngine").string();
        if (!dir.has_parent_path() || dir.parent_path() == dir) break;
        dir = dir.parent_path();
    }
    return fs::current_path().string();
}
} // namespace

std::map<std::string, std::string> Config::parseDotEnv(const std::string& text)
{
    std::map<std::string, std::string> out;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line))
    {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        if (line.rfind("export ", 0) == 0) line = trim(line.substr(7));
        const auto eq = line.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        std::string key = trim(line.substr(0, eq));
        std::string value = trim(line.substr(eq + 1));
        if (value.size() >= 2 &&
            ((value.front() == '"' && value.back() == '"') || (value.front() == '\'' && value.back() == '\'')))
        {
            value = value.substr(1, value.size() - 2);
        }
        else
        {
            // Strip an unquoted trailing comment.
            const auto hash = value.find(" #");
            if (hash != std::string::npos) value = trim(value.substr(0, hash));
        }
        out[key] = value;
    }
    return out;
}

Config Config::fromEnvironment()
{
    const std::string dotenv = findDotEnv();
    if (!dotenv.empty())
    {
        std::ifstream f(dotenv);
        std::stringstream ss;
        ss << f.rdbuf();
        for (const auto& [k, v] : parseDotEnv(ss.str()))
        {
            setenv(k.c_str(), v.c_str(), /*overwrite=*/0); // real env wins
        }
    }

    Config c;
    c.homeDir = detectHome();
    c.documentsDir = "data/documents";
    c.modelPath = "models/model.onnx";
    c.vocabPath = "models/vocab.txt";
    c.indexDir = "data/index";
    c.migrationsDir = "sql/migrations";

    readString("DOCUMENTS_DIR", c.documentsDir);
    readString("MODEL_PATH", c.modelPath);
    readString("VOCAB_PATH", c.vocabPath);
    readString("INDEX_DIR", c.indexDir);
    readString("MIGRATIONS_DIR", c.migrationsDir);

    readString("DB_HOST", c.dbHost);
    readString("DB_PORT", c.dbPort);
    readString("DB_NAME", c.dbName);
    readString("DB_USER", c.dbUser);
    readString("DB_PASSWORD", c.dbPassword);
    readNumber("DB_POOL_SIZE", c.dbPoolSize);
    readNumber("DB_BATCH_SIZE", c.dbBatchSize);

    readNumber("MAX_SEQ_LEN", c.maxSeqLen);
    readNumber("EMBED_BATCH_SIZE", c.embedBatchSize);
    readNumber("ORT_INTRA_OP_THREADS", c.ortIntraOpThreads);
    readNumber("ORT_INTER_OP_THREADS", c.ortInterOpThreads);

    readNumber("CHUNK_SIZE_TOKENS", c.chunkSizeTokens);
    readNumber("CHUNK_OVERLAP_TOKENS", c.chunkOverlapTokens);

    c.indexWorkers = std::max(1u, std::thread::hardware_concurrency() / 2);
    readNumber("INDEX_WORKERS", c.indexWorkers);
    readNumber("QUEUE_CAPACITY", c.queueCapacity);
    readString("WATCH_MODE", c.watchMode);
    readNumber("WATCH_INTERVAL_MS", c.watchIntervalMs);
    readNumber("MAX_FILE_BYTES", c.maxFileBytes);

    readString("INDEX_TYPE", c.indexType);
    readNumber("HNSW_M", c.hnswM);
    readNumber("HNSW_EF_CONSTRUCTION", c.hnswEfConstruction);
    readNumber("HNSW_EF_SEARCH", c.hnswEfSearch);
    readNumber("IVF_NLIST", c.ivfNlist);
    readNumber("IVF_NPROBE", c.ivfNprobe);

    readNumber("PREFILTER_MAX_SUBSET", c.prefilterMaxSubset);
    readNumber("RRF_K", c.rrfK);
    readNumber("MAX_RESULTS_LIMIT", c.maxResultsLimit);

    readNumber("RESULT_CACHE_CAPACITY", c.resultCacheCapacity);
    readNumber("RESULT_CACHE_TTL_SECONDS", c.resultCacheTtlSeconds);
    readNumber("EMBEDDING_CACHE_CAPACITY", c.embeddingCacheCapacity);
    readNumber("EMBEDDING_CACHE_TTL_SECONDS", c.embeddingCacheTtlSeconds);

    readNumber("API_PORT", c.apiPort);
    readNumber("API_THREADS", c.apiThreads);
    readNumber("MAX_REQUEST_BYTES", c.maxRequestBytes);
    readString("CORS_ORIGIN", c.corsOrigin);

    c.validate();
    return c;
}

std::string Config::resolve(const std::string& path) const
{
    if (path.empty()) return path;
    fs::path p(path);
    if (p.is_absolute()) return p.string();
    return (fs::path(homeDir) / p).lexically_normal().string();
}

void Config::validate() const
{
    auto require = [](bool ok, const std::string& msg)
    {
        if (!ok) throw std::invalid_argument("Invalid configuration: " + msg);
    };
    require(indexType == "flat" || indexType == "hnsw" || indexType == "ivf",
            "INDEX_TYPE must be flat, hnsw or ivf (got '" + indexType + "')");
    require(watchMode == "auto" || watchMode == "inotify" || watchMode == "poll" || watchMode == "off",
            "WATCH_MODE must be auto, inotify, poll or off");
    require(maxSeqLen >= 8 && maxSeqLen <= 512, "MAX_SEQ_LEN must be in [8, 512]");
    require(chunkSizeTokens >= 16 && chunkSizeTokens <= maxSeqLen - 2,
            "CHUNK_SIZE_TOKENS must be in [16, MAX_SEQ_LEN-2]");
    require(chunkOverlapTokens >= 0 && chunkOverlapTokens < chunkSizeTokens,
            "CHUNK_OVERLAP_TOKENS must be >= 0 and < CHUNK_SIZE_TOKENS");
    require(indexWorkers >= 1 && indexWorkers <= 256, "INDEX_WORKERS must be in [1, 256]");
    require(queueCapacity >= 1, "QUEUE_CAPACITY must be >= 1");
    require(embedBatchSize >= 1 && embedBatchSize <= 512, "EMBED_BATCH_SIZE must be in [1, 512]");
    require(ortIntraOpThreads >= 0, "ORT_INTRA_OP_THREADS must be >= 0 (0 = ORT default)");
    require(dbPoolSize >= 1, "DB_POOL_SIZE must be >= 1");
    require(dbBatchSize >= 1, "DB_BATCH_SIZE must be >= 1");
    require(hnswM >= 4 && hnswEfConstruction >= 8 && hnswEfSearch >= 1, "HNSW parameters out of range");
    require(ivfNlist >= 1 && ivfNprobe >= 1, "IVF parameters out of range");
    require(apiPort > 0 && apiPort < 65536, "API_PORT out of range");
    require(maxRequestBytes > 0, "MAX_REQUEST_BYTES must be > 0");
    require(maxResultsLimit >= 1, "MAX_RESULTS_LIMIT must be >= 1");
    require(watchIntervalMs >= 100, "WATCH_INTERVAL_MS must be >= 100");
}

std::string Config::describe() const
{
    std::ostringstream o;
    o << "home=" << homeDir << "\n"
      << "documents=" << resolve(documentsDir) << "\n"
      << "model=" << resolve(modelPath) << " vocab=" << resolve(vocabPath) << "\n"
      << "indexDir=" << resolve(indexDir) << " indexType=" << indexType << "\n"
      << "db=" << dbUser << "@" << dbHost << ":" << dbPort << "/" << dbName
      << " password=" << (dbPassword.empty() ? "(none)" : "(set)") << " pool=" << dbPoolSize << "\n"
      << "workers=" << indexWorkers << " queue=" << queueCapacity << " embedBatch=" << embedBatchSize
      << " ortIntraOp=" << ortIntraOpThreads << "\n"
      << "chunk=" << chunkSizeTokens << "/" << chunkOverlapTokens << " maxSeqLen=" << maxSeqLen << "\n"
      << "watch=" << watchMode << "@" << watchIntervalMs << "ms api=:" << apiPort;
    return o.str();
}
