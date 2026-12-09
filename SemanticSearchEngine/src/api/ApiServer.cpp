#include "api/ApiServer.h"
#include "search/QueryParser.h"
#include "search/HybridSearchEngine.h"
#include "parser/DocumentParser.h"
#include "monitor/DirectoryMonitor.h"
#include <crow.h>
#include <crow/multipart.h>
#include <iostream>
#include <vector>
#include <string>
#include <iomanip>
#include <fstream>
#include <sstream>
#include <filesystem>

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
    EmbeddingGenerator& generator,
    const std::string& faissPath,
    DirectoryMonitor* monitor
)
    : dbManager_(dbManager), faissIndex_(faissIndex), indexer_(indexer), generator_(generator), faissPath_(faissPath), monitor_(monitor)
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
        if (monitor_)
        {
            response["indexingStatus"] = monitor_->getIndexingStatus();
        }
        else
        {
            response["indexingStatus"] = "Not Monitored";
        }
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

    // 4b. POST /documents (Dynamic Document Ingestion)
    CROW_ROUTE(wrapper->app, "/documents").methods(crow::HTTPMethod::POST)
    ([this](const crow::request& req) {
        crow::multipart::message msg(req);

        std::cout << "Multipart parts received: " << msg.parts.size() << std::endl;
        for (const auto& part : msg.parts)
        {
            std::cout << "--- PART HEADERS ---" << std::endl;
            for (const auto& h : part.headers)
            {
                std::cout << h.first << " => " << h.second.value << std::endl;
                for (const auto& p : h.second.params)
                {
                    std::cout << "  Param: " << p.first << " => " << p.second << std::endl;
                }
            }
        }

        std::string author = "Unknown";
        std::string category = "General";
        std::string tags = "";

        // First find standard metadata text fields if present
        for (const auto& part : msg.parts)
        {
            auto cdHeader = part.get_header_object("Content-Disposition");
            if (!cdHeader.value.empty())
            {
                auto nameIt = cdHeader.params.find("name");
                if (nameIt != cdHeader.params.end())
                {
                    std::string fieldName = nameIt->second;
                    if (fieldName == "author") author = part.body;
                    else if (fieldName == "category") category = part.body;
                    else if (fieldName == "tags") tags = part.body;
                }
            }
        }

        std::vector<crow::json::wvalue> uploadedList;
        std::vector<crow::json::wvalue> skippedList;
        std::vector<crow::json::wvalue> failedList;

        // Process files
        for (const auto& part : msg.parts)
        {
            auto cdHeader = part.get_header_object("Content-Disposition");
            if (cdHeader.value.empty()) continue;

            auto fnIt = cdHeader.params.find("filename");
            if (fnIt == cdHeader.params.end()) continue; // Not a file part

            std::string filename = fnIt->second;
            if (filename.empty()) continue;

            // Supported extension verification
            std::string extension = "";
            size_t dotPos = filename.find_last_of('.');
            if (dotPos != std::string::npos)
            {
                extension = filename.substr(dotPos);
            }

            // Convert to lowercase
            std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) {
                return std::tolower(c);
            });

            if (extension != ".txt" && extension != ".pdf" && extension != ".docx" &&
                extension != ".md" && extension != ".html" && extension != ".htm" &&
                extension != ".csv" && extension != ".cpp" && extension != ".c" &&
                extension != ".h" && extension != ".hpp" && extension != ".java" &&
                extension != ".py" && extension != ".js" && extension != ".ts" &&
                extension != ".json" && extension != ".xml")
            {
                crow::json::wvalue failedDoc;
                failedDoc["filename"] = filename;
                failedDoc["status"] = "Unsupported file type.";
                failedList.push_back(std::move(failedDoc));
                continue;
            }

            // Write temporary/destination file to document ingestion folder
            std::string destPath = "../data/documents/" + filename;
            std::ofstream outFile(destPath, std::ios::binary);
            if (!outFile)
            {
                crow::json::wvalue failedDoc;
                failedDoc["filename"] = filename;
                failedDoc["status"] = "Failed to write file to disk.";
                failedList.push_back(std::move(failedDoc));
                continue;
            }
            outFile << part.body;
            outFile.close();

            // Calculate content checksum to prevent duplicate indexing
            unsigned long hash = 5381;
            for (char c : part.body)
            {
                hash = ((hash << 5) + hash) + c;
            }
            std::stringstream ss;
            ss << std::hex << hash;
            std::string checksum = ss.str();

            if (dbManager_.isConnected() && dbManager_.documentExistsByChecksum(checksum))
            {
                crow::json::wvalue skippedDoc;
                skippedDoc["filename"] = filename;
                skippedDoc["status"] = "duplicate (checksum match)";
                skippedList.push_back(std::move(skippedDoc));
                // Remove temporary file
                std::filesystem::remove(destPath);
                continue;
            }

            // Parse document content
            DocumentParser parser;
            Document doc = parser.parse(destPath);
            if (doc.content.empty() || doc.content == "Error opening file" || doc.content == "Format not supported")
            {
                crow::json::wvalue failedDoc;
                failedDoc["filename"] = filename;
                failedDoc["status"] = "Failed to parse document text content.";
                failedList.push_back(std::move(failedDoc));
                // Remove temporary file
                std::filesystem::remove(destPath);
                continue;
            }

            // Generate unique document ID
            int newDocId = indexer_.documentCount() + 1;
            doc.id = newDocId;
            doc.author = author;
            doc.category = category;
            doc.tags = tags;
            doc.checksum = checksum;

            // Generate Embedding Vector
            std::vector<float> embedding = generator_.generateEmbedding(doc.content);

            // Add Vector to FAISS in memory
            faissIndex_.addDocumentEmbedding(newDocId, embedding);

            // Persist updated FAISS index to file
            if (!faissPath_.empty())
            {
                faissIndex_.saveIndex(faissPath_);
            }

            // Store in Postgres and DocumentIndexer memory
            indexer_.addDocument(doc);
            if (dbManager_.isConnected())
            {
                dbManager_.insertDocument(doc);
            }

            crow::json::wvalue uploadedDoc;
            uploadedDoc["filename"] = filename;
            uploadedDoc["documentId"] = newDocId;
            uploadedDoc["status"] = "indexed";
            uploadedList.push_back(std::move(uploadedDoc));
        }

        crow::json::wvalue response;
        response["status"] = "success";
        response["uploaded"] = std::move(uploadedList);
        response["skipped"] = std::move(skippedList);
        response["failed"] = std::move(failedList);

        return crow::response(200, response);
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
    std::cout << "POST /documents" << std::endl;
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
