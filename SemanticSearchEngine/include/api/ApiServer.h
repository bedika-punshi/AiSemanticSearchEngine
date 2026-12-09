#pragma once

#include "database/DatabaseManager.h"
#include "indexing/FaissIndex.h"
#include "indexing/DocumentIndexer.h"
#include "embedding/EmbeddingGenerator.h"
#include <memory>

class DirectoryMonitor;

class ApiServer
{
public:
    ApiServer(
        DatabaseManager& dbManager,
        FaissIndex& faissIndex,
        DocumentIndexer& indexer,
        EmbeddingGenerator& generator,
        const std::string& faissPath = "../data/faiss_index/index.faiss",
        DirectoryMonitor* monitor = nullptr
    );
    ~ApiServer();

    // Starts the HTTP Server on the specified port.
    // This is a blocking call that starts the Crow event loop.
    void start(int port = 8080);

    // Stops the HTTP Server.
    void stop();

private:
    DatabaseManager& dbManager_;
    FaissIndex& faissIndex_;
    DocumentIndexer& indexer_;
    EmbeddingGenerator& generator_;
    std::string faissPath_;
    DirectoryMonitor* monitor_ = nullptr;

    void* crowAppPtr_ = nullptr; // Pointer to wrap the crow::SimpleApp instance
};
