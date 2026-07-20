#include "api/ApiServer.h"
#include "search/QueryParser.h"
#include "search/HybridSearchEngine.h"
#include <crow.h>
#include <iostream>
#include <vector>
#include <string>
#include <iomanip>

// Wrapper class to isolate Crow headers from ApiServer.h
class CrowAppWrapper
{
public:
    crow::SimpleApp app;
};

ApiServer::ApiServer(
    DatabaseManager& dbManager,
    FaissIndex& faissIndex,
    DocumentIndexer& indexer,
    EmbeddingGenerator& generator
)
    : dbManager_(dbManager), faissIndex_(faissIndex), indexer_(indexer), generator_(generator)
{
}

ApiServer::~ApiServer()
{
    stop();
}

void ApiServer::start(int port)
{
    std::cout << "Starting HTTP Server...\n" << std::endl;

    auto* wrapper = new CrowAppWrapper();
    crowAppPtr_ = wrapper;

    // 1. GET /
    CROW_ROUTE(wrapper->app, "/")
    ([]() {
        crow::json::wvalue response;
        response["message"] = "Welcome to the AI Semantic Search Engine API";
        response["version"] = "1.0.0";

        std::vector<std::string> endpoints = {
            "GET /",
            "GET /health",
            "GET /search?q=<query>",
            "GET /documents",
            "GET /documents/<id>",
            "GET /history",
            "GET /stats"
        };
        response["endpoints"] = std::move(endpoints);
        return crow::response(200, response);
    });

    // 2. GET /health
    CROW_ROUTE(wrapper->app, "/health")
    ([this]() {
        crow::json::wvalue response;
        response["status"] = "OK";
        response["database"] = dbManager_.isConnected() ? "Connected" : "Disconnected";
        response["faiss"] = (faissIndex_.totalVectors() >= 0) ? "Loaded" : "Not Loaded";
        response["indexedDocuments"] = indexer_.documentCount();
        return crow::response(200, response);
    });

    // 3. GET /search
    CROW_ROUTE(wrapper->app, "/search")
    ([this](const crow::request& req) {
        const char* queryStr = req.url_params.get("q");
        if (!queryStr || std::string(queryStr).empty())
        {
            crow::json::wvalue errResponse;
            errResponse["error"] = "Query parameter 'q' is required";
            return crow::response(400, errResponse);
        }

        std::string q = queryStr;

        QueryParser parser;
        SearchQuery parsedQuery = parser.parse(q);

        HybridSearchEngine searchEngine(indexer_, faissIndex_, generator_, dbManager_);
        searchEngine.setDbEnabled(dbManager_.isConnected());

        std::vector<SearchResult> results = searchEngine.search(parsedQuery, 5);

        // Save to postgres search history logs if active
        if (dbManager_.isConnected())
        {
            dbManager_.saveSearchHistory(q, static_cast<int>(results.size()));
        }

        std::vector<crow::json::wvalue> resultsJson;
        resultsJson.reserve(results.size());
        for (const auto& res : results)
        {
            crow::json::wvalue resVal;
            resVal["documentId"] = res.documentId;
            resVal["title"] = res.title;
            resVal["filePath"] = res.filePath;
            resVal["fileType"] = res.fileType;
            resVal["similarity"] = res.similarity;
            resVal["snippet"] = res.snippet;
            resultsJson.push_back(std::move(resVal));
        }

        return crow::response(200, crow::json::wvalue(resultsJson));
    });

    // 4. GET /documents
    CROW_ROUTE(wrapper->app, "/documents")
    ([this]() {
        std::vector<Document> docs;
        if (dbManager_.isConnected())
        {
            docs = dbManager_.getAllDocuments();
        }
        else
        {
            docs = indexer_.getAllDocuments();
        }

        std::vector<crow::json::wvalue> docsJson;
        docsJson.reserve(docs.size());
        for (const auto& doc : docs)
        {
            crow::json::wvalue docVal;
            docVal["id"] = doc.id;
            docVal["title"] = doc.title;
            docVal["filePath"] = doc.filePath;
            docVal["fileType"] = doc.fileType;
            docVal["author"] = doc.author;
            docVal["category"] = doc.category;
            docVal["tags"] = doc.tags;
            docVal["fileSize"] = doc.fileSize;
            docVal["createdAt"] = doc.createdAt;
            docsJson.push_back(std::move(docVal));
        }

        return crow::response(200, crow::json::wvalue(docsJson));
    });

    // 5. GET /documents/<id>
    CROW_ROUTE(wrapper->app, "/documents/<int>")
    ([this](int id) {
        std::optional<Document> docOpt;
        if (dbManager_.isConnected())
        {
            docOpt = dbManager_.getDocument(id);
        }
        else
        {
            const Document* docPtr = indexer_.getDocumentById(id);
            if (docPtr)
            {
                docOpt = *docPtr;
            }
        }

        if (!docOpt.has_value())
        {
            crow::json::wvalue errResponse;
            errResponse["error"] = "Document with ID " + std::to_string(id) + " not found";
            return crow::response(404, errResponse);
        }

        const auto& doc = docOpt.value();
        crow::json::wvalue docVal;
        docVal["id"] = doc.id;
        docVal["title"] = doc.title;
        docVal["filePath"] = doc.filePath;
        docVal["fileType"] = doc.fileType;
        docVal["author"] = doc.author;
        docVal["category"] = doc.category;
        docVal["tags"] = doc.tags;
        docVal["fileSize"] = doc.fileSize;
        docVal["createdAt"] = doc.createdAt;

        return crow::response(200, docVal);
    });

    // 6. GET /history
    CROW_ROUTE(wrapper->app, "/history")
    ([this]() {
        if (!dbManager_.isConnected())
        {
            crow::json::wvalue errResponse;
            errResponse["error"] = "PostgreSQL is currently unavailable";
            return crow::response(503, errResponse);
        }

        auto history = dbManager_.getSearchHistory();
        std::vector<crow::json::wvalue> historyJson;
        historyJson.reserve(history.size());
        for (const auto& entry : history)
        {
            crow::json::wvalue entryVal;
            entryVal["query"] = entry.query;
            entryVal["searchedAt"] = entry.searchedAt;
            entryVal["resultCount"] = entry.resultCount;
            historyJson.push_back(std::move(entryVal));
        }

        return crow::response(200, crow::json::wvalue(historyJson));
    });

    // 7. GET /stats
    CROW_ROUTE(wrapper->app, "/stats")
    ([this]() {
        crow::json::wvalue response;
        response["totalDocuments"] = indexer_.documentCount();

        if (dbManager_.isConnected())
        {
            auto stats = dbManager_.getSearchStats();
            response["totalQueries"] = stats.first;
            response["averageResultCount"] = stats.second;
        }
        else
        {
            response["totalQueries"] = 0;
            response["averageResultCount"] = 0.0;
            response["databaseStatus"] = "PostgreSQL is currently unavailable";
        }

        return crow::response(200, response);
    });

    std::cout << "Listening on:\n\nhttp://localhost:" << port << "\n" << std::endl;
    std::cout << "Registered Routes:\n" << std::endl;
    std::cout << "GET /" << std::endl;
    std::cout << "GET /health" << std::endl;
    std::cout << "GET /search" << std::endl;
    std::cout << "GET /documents" << std::endl;
    std::cout << "GET /documents/<id>" << std::endl;
    std::cout << "GET /history" << std::endl;
    std::cout << "GET /stats\n" << std::endl;

    // Start Crow event loop
    wrapper->app.port(port).multithreaded().run();
}

void ApiServer::stop()
{
    if (crowAppPtr_)
    {
        auto* wrapper = static_cast<CrowAppWrapper*>(crowAppPtr_);
        wrapper->app.stop();
        delete wrapper;
        crowAppPtr_ = nullptr;
    }
}
