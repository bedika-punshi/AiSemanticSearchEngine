#pragma once

#include "database/DatabaseManager.h"
#include "indexing/FaissIndex.h"
#include "indexing/DocumentIndexer.h"
#include "embedding/EmbeddingGenerator.h"
#include <memory>

class ApiServer
{
public:
    ApiServer(
        DatabaseManager& dbManager,
        FaissIndex& faissIndex,
        DocumentIndexer& indexer,
        EmbeddingGenerator& generator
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

    void* crowAppPtr_ = nullptr; // Pointer to wrap the crow::SimpleApp instance
};
