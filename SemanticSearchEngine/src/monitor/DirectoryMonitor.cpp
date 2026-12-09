#include "monitor/DirectoryMonitor.h"
#include "parser/DocumentParser.h"
#include <iostream>
#include <sstream>
#include <algorithm>

DirectoryMonitor::DirectoryMonitor(
    const std::string& directoryPath,
    DatabaseManager& dbManager,
    FaissIndex& faissIndex,
    DocumentIndexer& indexer,
    EmbeddingGenerator& generator,
    const std::string& faissPath
)
    : directoryPath_(directoryPath),
      dbManager_(dbManager),
      faissIndex_(faissIndex),
      indexer_(indexer),
      generator_(generator),
      faissPath_(faissPath)
{
}

DirectoryMonitor::~DirectoryMonitor()
{
    stop();
}

void DirectoryMonitor::start(int pollIntervalMs)
{
    pollIntervalMs_ = pollIntervalMs;
    stopRequested_ = false;

    // First scan to populate initial file states (avoids re-indexing files that are already indexed)
    if (std::filesystem::exists(directoryPath_) && std::filesystem::is_directory(directoryPath_))
    {
        for (const auto& entry : std::filesystem::directory_iterator(directoryPath_))
        {
            if (entry.is_regular_file() && isSupportedFormat(entry.path().string()))
            {
                fileState_[entry.path().string()] = entry.last_write_time();
            }
        }
    }

    workerThread_ = std::thread(&DirectoryMonitor::run, this);
    std::cout << "[Monitor] Directory monitoring started on: " << directoryPath_ << std::endl;
}

void DirectoryMonitor::stop()
{
    stopRequested_ = true;
    if (workerThread_.joinable())
    {
        workerThread_.join();
    }
    std::cout << "[Monitor] Directory monitoring stopped." << std::endl;
}

std::string DirectoryMonitor::getIndexingStatus() const
{
    std::lock_guard<std::mutex> lock(statusMutex_);
    return indexingStatus_;
}

void DirectoryMonitor::setIndexingStatus(const std::string& status)
{
    std::lock_guard<std::mutex> lock(statusMutex_);
    indexingStatus_ = status;
}

void DirectoryMonitor::run()
{
    while (!stopRequested_)
    {
        try
        {
            scanMonitoredDirectory();
        }
        catch (const std::exception& e)
        {
            std::cerr << "[Monitor] Error scanning directory: " << e.what() << std::endl;
        }

        // Sleep for pollIntervalMs_ or check stopRequested_ frequently
        int elapsed = 0;
        while (elapsed < pollIntervalMs_ && !stopRequested_)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            elapsed += 100;
        }
    }
}

void DirectoryMonitor::scanMonitoredDirectory()
{
    if (!std::filesystem::exists(directoryPath_) || !std::filesystem::is_directory(directoryPath_))
    {
        return;
    }

    std::unordered_map<std::string, std::filesystem::file_time_type> currentFiles;

    // 1. Gather all files currently in the directory
    for (const auto& entry : std::filesystem::directory_iterator(directoryPath_))
    {
        if (entry.is_regular_file() && isSupportedFormat(entry.path().string()))
        {
            currentFiles[entry.path().string()] = entry.last_write_time();
        }
    }

    // 2. Identify additions and modifications
    for (const auto& [filePath, lastWriteTime] : currentFiles)
    {
        auto it = fileState_.find(filePath);
        if (it == fileState_.end())
        {
            // Addition!
            handleFileAddition(filePath);
        }
        else if (lastWriteTime > it->second)
        {
            // Modification!
            handleFileModification(filePath);
        }
    }

    // 3. Identify deletions
    std::vector<std::string> deletedFiles;
    for (const auto& [filePath, _] : fileState_)
    {
        if (currentFiles.find(filePath) == currentFiles.end())
        {
            deletedFiles.push_back(filePath);
        }
    }

    for (const auto& filePath : deletedFiles)
    {
        handleFileDeletion(filePath);
    }

    // Update tracking state
    fileState_ = std::move(currentFiles);
}

void DirectoryMonitor::handleFileAddition(const std::string& filePath)
{
    std::filesystem::path pathObj(filePath);
    std::string filename = pathObj.filename().string();
    std::cout << "[Monitor] Detected file addition: " << filename << std::endl;
    setIndexingStatus("Indexing " + filename + "...");

    try
    {
        // Parse the document
        DocumentParser parser;
        Document doc = parser.parse(filePath);

        if (doc.content.empty() || doc.content.rfind("Error", 0) == 0)
        {
            std::cerr << "[Monitor] Failed to parse content of added file: " << filename << std::endl;
            setIndexingStatus("Idle");
            return;
        }

        // Calculate content checksum to prevent duplicate indexing
        unsigned long hash = 5381;
        for (char c : doc.content)
        {
            hash = ((hash << 5) + hash) + c;
        }
        std::stringstream ss;
        ss << std::hex << hash;
        std::string checksum = ss.str();
        doc.checksum = checksum;

        if (dbManager_.isConnected() && dbManager_.documentExistsByChecksum(checksum))
        {
            std::cout << "[Monitor] Skipping duplicate addition (checksum match): " << filename << std::endl;
            setIndexingStatus("Idle");
            return;
        }

        // Add to indexer and get new unique ID
        int newDocId = indexer_.documentCount() + 1;
        doc.id = newDocId;

        // Generate embedding
        std::vector<float> embedding = generator_.generateEmbedding(doc.content);

        // Add to FAISS and persist
        faissIndex_.addDocumentEmbedding(newDocId, embedding);
        if (!faissPath_.empty())
        {
            faissIndex_.saveIndex(faissPath_);
        }

        // Store in indexer and PostgreSQL
        indexer_.addDocument(doc);
        if (dbManager_.isConnected())
        {
            dbManager_.insertDocument(doc);
        }

        std::cout << "[Monitor] Successfully indexed added file: " << filename << " (ID: " << newDocId << ")" << std::endl;
    }
    catch (const std::exception& e)
    {
        std::cerr << "[Monitor] Error processing addition for " << filename << ": " << e.what() << std::endl;
    }

    setIndexingStatus("Idle");
}

void DirectoryMonitor::handleFileModification(const std::string& filePath)
{
    std::filesystem::path pathObj(filePath);
    std::string filename = pathObj.filename().string();
    std::cout << "[Monitor] Detected file modification: " << filename << std::endl;

    try
    {
        // Find existing document ID by matching path
        int existingId = -1;
        for (const auto& doc : indexer_.getAllDocuments())
        {
            if (doc.filePath == filePath)
            {
                existingId = doc.id;
                break;
            }
        }

        // Parse modified document
        DocumentParser parser;
        Document doc = parser.parse(filePath);

        if (doc.content.empty() || doc.content.rfind("Error", 0) == 0)
        {
            std::cerr << "[Monitor] Failed to parse modified file: " << filename << std::endl;
            return;
        }

        // Check if checksum has actually changed
        unsigned long hash = 5381;
        for (char c : doc.content)
        {
            hash = ((hash << 5) + hash) + c;
        }
        std::stringstream ss;
        ss << std::hex << hash;
        std::string checksum = ss.str();
        doc.checksum = checksum;

        if (existingId != -1)
        {
            const Document* oldDoc = indexer_.getDocumentById(existingId);
            if (oldDoc && oldDoc->checksum == checksum)
            {
                // Content is identical, skip (avoid redundant embeddings generation)
                return;
            }

            // Remove old mapping and records
            setIndexingStatus("Updating " + filename + "...");
            faissIndex_.removeDocumentMapping(existingId);
            indexer_.removeDocument(existingId);
            if (dbManager_.isConnected())
            {
                dbManager_.deleteDocument(existingId);
            }
        }
        else
        {
            setIndexingStatus("Indexing " + filename + "...");
        }

        // Treat modified content as a new ingestion
        int newDocId = indexer_.documentCount() + 1;
        doc.id = newDocId;

        std::vector<float> embedding = generator_.generateEmbedding(doc.content);
        faissIndex_.addDocumentEmbedding(newDocId, embedding);
        if (!faissPath_.empty())
        {
            faissIndex_.saveIndex(faissPath_);
        }

        indexer_.addDocument(doc);
        if (dbManager_.isConnected())
        {
            dbManager_.insertDocument(doc);
        }

        std::cout << "[Monitor] Successfully updated modified file: " << filename << " (New ID: " << newDocId << ")" << std::endl;
    }
    catch (const std::exception& e)
    {
        std::cerr << "[Monitor] Error processing modification for " << filename << ": " << e.what() << std::endl;
    }

    setIndexingStatus("Idle");
}

void DirectoryMonitor::handleFileDeletion(const std::string& filePath)
{
    std::filesystem::path pathObj(filePath);
    std::string filename = pathObj.filename().string();
    std::cout << "[Monitor] Detected file deletion: " << filename << std::endl;

    try
    {
        // Find existing document ID by matching path
        int existingId = -1;
        for (const auto& doc : indexer_.getAllDocuments())
        {
            if (doc.filePath == filePath)
            {
                existingId = doc.id;
                break;
            }
        }

        if (existingId != -1)
        {
            setIndexingStatus("Deleting " + filename + "...");

            // Remove from FAISS mapping
            faissIndex_.removeDocumentMapping(existingId);
            if (!faissPath_.empty())
            {
                faissIndex_.saveIndex(faissPath_);
            }

            // Remove from indexer memory and database
            indexer_.removeDocument(existingId);
            if (dbManager_.isConnected())
            {
                dbManager_.deleteDocument(existingId);
            }

            std::cout << "[Monitor] Successfully deleted document from indexes: " << filename << " (ID: " << existingId << ")" << std::endl;
        }
    }
    catch (const std::exception& e)
    {
        std::cerr << "[Monitor] Error processing deletion for " << filename << ": " << e.what() << std::endl;
    }

    setIndexingStatus("Idle");
}

bool DirectoryMonitor::isSupportedFormat(const std::string& filePath) const
{
    std::filesystem::path pathObj(filePath);
    std::string ext = pathObj.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return std::tolower(c);
    });

    return (ext == ".txt" || ext == ".pdf" || ext == ".docx" || ext == ".md" ||
            ext == ".html" || ext == ".htm" || ext == ".csv" ||
            ext == ".cpp" || ext == ".c" || ext == ".h" || ext == ".hpp" ||
            ext == ".java" || ext == ".py" || ext == ".js" || ext == ".ts" ||
            ext == ".json" || ext == ".xml");
}
