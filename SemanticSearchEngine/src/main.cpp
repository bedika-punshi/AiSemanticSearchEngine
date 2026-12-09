// search_engine: REST server and command-line tools.
//
//   search_engine [serve] [DOCUMENTS_DIR]   start the API (default command)
//   search_engine index [--full]            incremental scan of DOCUMENTS_DIR, then exit
//   search_engine rebuild-index             rebuild the FAISS file from PostgreSQL
//   search_engine migrate                   apply SQL migrations only
//   search_engine search [--mode M] [--limit N] QUERY...
//   search_engine recall [--queries F] [--field short|query] [--k 10] [--limit N] [--out F]
//   search_engine config                    print the effective configuration
#include <csignal>
#include <filesystem>
#include <iostream>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

#include <fstream>

#include "api/ApiServer.h"
#include "app/Application.h"
#include "config/Config.h"
#include "indexing/RecallBenchmark.h"
#include "monitor/FileWatcher.h"
#include "search/QueryParser.h"
#include "util/Log.h"

namespace
{
ApiServer* gServer = nullptr;

void onSignal(int)
{
    if (gServer) gServer->stop();
}

void usage()
{
    std::cout << "usage: search_engine [command] [options]\n\n"
                 "commands:\n"
                 "  serve [DOCUMENTS_DIR]         start the REST API (default); indexes in the background\n"
                 "  index [--full]                incremental scan of DOCUMENTS_DIR, then exit\n"
                 "                                (--full re-verifies every file by SHA-256)\n"
                 "  rebuild-index                 rebuild the vector index file from PostgreSQL\n"
                 "  migrate                       apply database migrations and exit\n"
                 "  search [--mode hybrid|semantic|keyword] [--limit N] QUERY...\n"
                 "  recall [--queries FILE] [--field short|query] [--k 10] [--limit N] [--out FILE]\n"
                 "                                recall@k of HNSW and IVF against exact (Flat) search over\n"
                 "                                the stored embeddings, with an efSearch/nprobe sweep\n"
                 "  config                        print the effective configuration\n\n"
                 "Configuration comes from environment variables / .env (see .env.example).\n";
}

void printReport(const IndexRunReport& r)
{
    const PipelineStats& s = r.stats;
    nlohmann::json j{{"scanned", r.scanned},
                     {"unchanged", r.unchanged},
                     {"inserted", s.inserted},
                     {"updated", s.updated},
                     {"touched", s.touched},
                     {"deleted", s.deleted},
                     {"duplicates", s.duplicates},
                     {"failed", s.failed},
                     {"chunksAdded", s.chunksAdded},
                     {"chunksRemoved", s.chunksRemoved},
                     {"seconds", s.seconds},
                     {"generation", s.generation},
                     {"workerParseSeconds", s.workerParseSeconds},
                     {"workerEmbedSeconds", s.workerEmbedSeconds},
                     {"writerDbSeconds", s.writerDbSeconds},
                     {"writerIndexSeconds", s.writerIndexSeconds},
                     {"error", r.error}};
    std::cout << j.dump(2) << std::endl;
}

int serve(Application& app)
{
    const Config& c = app.config();
    IndexManager& indexer = app.indexer();
    indexer.startBackground();
    indexer.requestRescan(false, "startup");

    std::unique_ptr<FileWatcher> watcher;
    const auto mode = FileWatcher::parseMode(c.watchMode);
    if (mode != FileWatcher::Mode::Off)
    {
        watcher = std::make_unique<FileWatcher>(app.documentsRoot(), app.registry(), mode, c.watchIntervalMs,
                                                std::vector<std::string>{c.resolve(c.indexDir)},
                                                [&indexer] { indexer.requestRescan(false, "watcher"); });
        watcher->start();
    }

    ApiServer server(app, watcher.get());
    gServer = &server;
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    server.run(c.apiPort, c.apiThreads);
    gServer = nullptr;

    LOG_INFO("app", "shutting down");
    if (watcher) watcher->stop();
    indexer.stopBackground();
    return 0;
}

int search(Application& app, const std::vector<std::string>& args)
{
    SearchRequest r;
    std::string q;
    for (size_t i = 0; i < args.size(); ++i)
    {
        if (args[i] == "--mode" && i + 1 < args.size())
            r.mode = parseSearchMode(args[++i]);
        else if (args[i] == "--limit" && i + 1 < args.size())
            r.limit = std::stoi(args[++i]);
        else
            q += (q.empty() ? "" : " ") + args[i];
    }
    const SearchQuery parsed = QueryParser().parse(q);
    r.query = parsed.semanticQuery;
    r.filter.author = parsed.author;
    r.filter.category = parsed.category;
    r.filter.tag = parsed.tag;
    r.filter.fileType = parsed.fileType;
    const SearchResponse res = app.search().search(r);
    nlohmann::json out = nlohmann::json::array();
    for (const auto& h : res.hits)
        out.push_back({{"documentId", h.document.id},
                       {"title", h.document.title},
                       {"filePath", h.document.filePath},
                       {"score", h.score},
                       {"snippet", h.snippet}});
    std::cout << out.dump(2) << "\n# total=" << res.total << " strategy=" << res.strategy << std::endl;
    return 0;
}
int recall(Application& app, const std::vector<std::string>& args)
{
    std::string queriesPath = app.config().resolve("data/eval/queries.jsonl"), field = "short", outPath;
    int k = 10;
    size_t limit = 0;
    for (size_t i = 0; i + 1 < args.size(); i += 2)
    {
        if (args[i] == "--queries")
            queriesPath = args[i + 1];
        else if (args[i] == "--field")
            field = args[i + 1];
        else if (args[i] == "--k")
            k = std::stoi(args[i + 1]);
        else if (args[i] == "--limit")
            limit = static_cast<size_t>(std::stoul(args[i + 1]));
        else if (args[i] == "--out")
            outPath = args[i + 1];
        else
            throw std::invalid_argument("unknown option " + args[i]);
    }
    std::ifstream in(queriesPath);
    if (!in) throw std::runtime_error("cannot read " + queriesPath + " (run scripts/fetch_eval_corpus.py)");
    std::vector<std::string> texts;
    for (std::string line; std::getline(in, line) && (limit == 0 || texts.size() < limit);)
        if (!line.empty()) texts.push_back(nlohmann::json::parse(line).at(field).get<std::string>());
    if (texts.empty()) throw std::runtime_error("no queries in " + queriesPath);
    const auto vectors = app.embedder().embedBatch(texts);
    const auto points = measureRecall(app.db(), app.vectorIndexOptions(), vectors, k, RecallSweep{});
    nlohmann::json out = nlohmann::json::array();
    for (const auto& p : points)
        out.push_back({{"index", p.index},
                       {"params", p.params},
                       {"k", p.k},
                       {"recall", p.recall},
                       {"meanMs", p.meanMs},
                       {"p50Ms", p.p50Ms},
                       {"p99Ms", p.p99Ms},
                       {"buildSeconds", p.buildSeconds},
                       {"vectors", p.vectors},
                       {"queries", p.queries},
                       {"queryField", field}});
    std::cout << out.dump(2) << std::endl;
    if (!outPath.empty()) std::ofstream(outPath) << out.dump(2) << "\n";
    return 0;
}
} // namespace

int main(int argc, char* argv[])
{
    std::vector<std::string> args(argv + 1, argv + argc);
    std::string command = "serve";
    if (!args.empty())
    {
        if (args[0] == "-h" || args[0] == "--help" || args[0] == "help")
        {
            usage();
            return 0;
        }
        static const std::vector<std::string> commands = {"serve",  "index",  "rebuild-index", "migrate",
                                                          "search", "recall", "config"};
        if (std::find(commands.begin(), commands.end(), args[0]) != commands.end())
        {
            command = args[0];
            args.erase(args.begin());
        }
        else if (!std::filesystem::is_directory(args[0]))
        {
            std::cerr << "unknown command: " << args[0] << "\n\n";
            usage();
            return 2;
        }
    }

    try
    {
        Config config = Config::fromEnvironment();
        // Backwards compatible: "search_engine <dir>" / "search_engine serve <dir>"
        if (command == "serve" && !args.empty()) config.documentsDir = std::filesystem::absolute(args[0]).string();
        config.validate();

        if (command == "config")
        {
            std::cout << config.describe();
            return 0;
        }
        if (command == "migrate")
        {
            auto db = Database::fromConfig(config);
            for (const auto& m : db->migrate(config.resolve(config.migrationsDir)))
                std::cout << "applied " << m << "\n";
            std::cout << "schema up to date" << std::endl;
            return 0;
        }

        Application app(config);
        if (command == "serve") return serve(app);
        if (command == "index")
        {
            const bool full = !args.empty() && args[0] == "--full";
            const IndexRunReport r = app.indexer().rescan(full, "cli");
            printReport(r);
            return r.error.empty() ? 0 : 1;
        }
        if (command == "rebuild-index")
        {
            app.indexer().rebuildVectorIndex();
            std::cout << app.index().describe() << std::endl;
            return 0;
        }
        if (command == "search") return search(app, args);
        if (command == "recall") return recall(app, args);
    }
    catch (const std::exception& e)
    {
        LOG_ERROR("app", e.what());
        return 1;
    }
    return 0;
}
