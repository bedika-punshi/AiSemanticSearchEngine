#pragma once

#include <string>
#include <unordered_map>
#include <filesystem>
#include <thread>
#include <atomic>
#include <mutex>
#include "database/DatabaseManager.h"
#include "indexing/FaissIndex.h"
#include "indexing/DocumentIndexer.h"
#include "embedding/EmbeddingGenerator.h"

class DirectoryMonitor
{
public:
    DirectoryMonitor(
        const std::string& directoryPath,
        DatabaseManager& dbManager,
        FaissIndex& faissIndex,
        DocumentIndexer& indexer,
        EmbeddingGenerator& generator,
        const std::string& faissPath = "../data/faiss_index/index.faiss"
    );
    ~DirectoryMonitor();

    // Starts monitoring the directory in a background thread.
    void start(int pollIntervalMs = 2000);

    // Stops the monitoring thread.
    void stop();

    // Returns the current status of the indexing pipeline.
    std::string getIndexingStatus() const;

private:
    std::string directoryPath_;
    DatabaseManager& dbManager_;
    FaissIndex& faissIndex_;
    DocumentIndexer& indexer_;
    EmbeddingGenerator& generator_;
    std::string faissPath_;

    std::thread workerThread_;
    std::atomic<bool> stopRequested_{false};
    int pollIntervalMs_ = 2000;

    mutable std::mutex statusMutex_;
    std::string indexingStatus_ = "Idle";

    // Track file paths and their last modified time
    std::unordered_map<std::string, std::filesystem::file_time_type> fileState_;

    void run();
    void scanMonitoredDirectory();
    
    // Process actions
    void handleFileAddition(const std::string& filePath);
    void handleFileModification(const std::string& filePath);
    void handleFileDeletion(const std::string& filePath);

    bool isSupportedFormat(const std::string& filePath) const;
    void setIndexingStatus(const std::string& status);
};
