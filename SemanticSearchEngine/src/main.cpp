#include <iostream>
#include <stdexcept>
#include <filesystem>
#include "parser/DocumentParser.h"
#include "indexing/DocumentIndexer.h"
#include "embedding/EmbeddingGenerator.h"
#include "indexing/FaissIndex.h"
#include "search/SearchEngine.h"
#include "search/QueryParser.h"
#include "search/HybridSearchEngine.h"
#include "api/ApiServer.h"
#include "database/DatabaseManager.h"
#include "models/Document.h"
#include "monitor/DirectoryMonitor.h"
#include "config/Config.h"

int main(int argc, char* argv[])
{
    // 1. Configuration comes from environment variables (and an optional .env file).
    Config config;
    try
    {
        config = Config::fromEnvironment();
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << std::endl;
        return 2;
    }
    std::string directoryPath = config.resolve(config.documentsDir);
    std::string modelPath = config.resolve(config.modelPath);
    std::string vocabPath = config.resolve(config.vocabPath);
    std::string faissPath = config.resolve(config.indexDir) + "/index.faiss";
    std::string dbConfigPath = "(environment)";

    // Allow command line override for the directory path
    if (argc > 1)
    {
        directoryPath = argv[1];
    }

    std::cout << "Starting Semantic Search Engine Pipeline..." << std::endl;
    std::cout << "Scanning directory: " << directoryPath << std::endl;
    std::cout << "Model path:         " << modelPath << std::endl;
    std::cout << "Vocabulary path:    " << vocabPath << std::endl;
    std::cout << "FAISS index path:   " << faissPath << std::endl;
    std::cout << "Database config:    " << dbConfigPath << std::endl;
    std::cout << "----------------------------------------" << std::endl;

    // 2. Initialize modules
    const ParserRegistry parserRegistry = ParserRegistry::withDefaults();
    DocumentParser parser(parserRegistry, config.maxFileBytes);
    DocumentIndexer indexer;
    EmbeddingGenerator generator;
    FaissIndex faissIndex;
    DatabaseManager dbManager;

    try
    {
        // Connect to PostgreSQL and create tables
        bool dbEnabled = false;
        if (dbManager.connect(config))
        {
            if (dbManager.createTables())
            {
                dbEnabled = true;
            }
        }
        else
        {
            std::cout << "Warning: PostgreSQL database is unavailable. Metadata storage and search history logging will be disabled.\n" << std::endl;
        }

        // 3. Scan and parse documents
        std::vector<Document> parsedDocs = parser.parseDirectory(directoryPath);
        std::cout << "Successfully parsed " << parsedDocs.size() << " documents." << std::endl;
        std::cout << "----------------------------------------" << std::endl;

        // 4. Index documents
        indexer.addDocuments(parsedDocs);
        std::cout << "Total Indexed Documents: " << indexer.documentCount() << std::endl;
        std::cout << "----------------------------------------" << std::endl;

        // Insert documents into PostgreSQL
        if (dbEnabled)
        {
            for (const auto& doc : indexer.getAllDocuments())
            {
                dbManager.insertDocument(doc);
            }
            std::cout << "Connected to PostgreSQL.\n" << std::endl;
            std::cout << "Tables ready.\n" << std::endl;
            std::cout << "Documents stored:\n" << dbManager.getAllDocuments().size() << "\n" << std::endl;
            std::cout << "Search history enabled." << std::endl;
            std::cout << "----------------------------------------" << std::endl;
        }

        // 5. Load embedding model
        std::cout << "Loading ONNX model and tokenizer vocabulary..." << std::endl;
        EmbeddingOptions embeddingOptions;
        embeddingOptions.maxSeqLen = static_cast<std::size_t>(config.maxSeqLen);
        embeddingOptions.batchSize = static_cast<std::size_t>(config.embedBatchSize);
        embeddingOptions.intraOpThreads = config.ortIntraOpThreads;
        embeddingOptions.interOpThreads = config.ortInterOpThreads;
        generator.load(modelPath, vocabPath, embeddingOptions);
        std::cout << "ONNX model loaded successfully." << std::endl;
        std::cout << "----------------------------------------" << std::endl;

        // 6. Generate embeddings for all documents
        std::cout << "Generating vector embeddings for documents..." << std::endl;
        const auto& indexedDocs = indexer.getAllDocuments();
        std::vector<std::string> texts;
        for (const auto& d : indexedDocs) texts.push_back(d.content);
        std::vector<std::vector<float>> embeddings = generator.embedBatch(texts);

        // 7. Initialize FAISS index
        std::cout << "----------------------------------------" << std::endl;
        std::cout << "Initializing FAISS Index..." << std::endl;
        int embeddingDimension = 384;
        if (!faissIndex.initialize(embeddingDimension))
        {
            std::cerr << "Fatal Error: Failed to initialize FAISS index!" << std::endl;
            return 1;
        }

        // 8. Add embeddings to FAISS index
        std::cout << "Adding document embeddings to FAISS index..." << std::endl;
        faissIndex.addDocumentEmbeddings(indexedDocs, embeddings);
        std::cout << "Indexing succeeded." << std::endl;
        std::cout << "Total Indexed Vectors: " << faissIndex.totalVectors() << std::endl;
        std::cout << "----------------------------------------" << std::endl;

        // Print Document ID <-> FAISS Vector ID mapping
        std::cout << "Document ID <-> FAISS Vector ID Mapping:" << std::endl;
        for (size_t i = 0; i < indexedDocs.size(); ++i)
        {
            std::cout << "FAISS Vector ID: " << i << " <-> Document ID: " << indexedDocs[i].id 
                      << " (Title: " << indexedDocs[i].title << ")" << std::endl;
        }
        std::cout << "----------------------------------------" << std::endl;

        // 9. Save FAISS index
        std::cout << "Saving FAISS Index to disk..." << std::endl;
        // Create directory structure if it doesn't exist
        std::filesystem::create_directories(std::filesystem::path(faissPath).parent_path());
        faissIndex.saveIndex(faissPath);
        std::cout << "----------------------------------------" << std::endl;

        // 10. Load FAISS index and verify
        std::cout << "Verifying persistence: Loading FAISS Index from disk..." << std::endl;
        FaissIndex loadedIndex;
        loadedIndex.loadIndex(faissPath);
        std::cout << "Loaded Index Vector Count: " << loadedIndex.totalVectors() << std::endl;
        std::cout << "Verification Succeeded!" << std::endl;
        std::cout << "----------------------------------------" << std::endl;

        // 11. Start Directory Monitor
        std::cout << "Starting Directory Monitor on: " << directoryPath << "..." << std::endl;
        DirectoryMonitor monitor(directoryPath, dbManager, loadedIndex, indexer, generator, faissPath);
        monitor.start();

        // 12. Initialize and Start API Server
        ApiServer apiServer(dbManager, loadedIndex, indexer, generator, faissPath, &monitor);
        apiServer.start(8080);

        // 13. Stop Directory Monitor upon server exit
        monitor.stop();
    }
    catch (const std::exception& e)
    {
        std::cerr << "Fatal Exception: " << e.what() << std::endl;
        return 1;
    }

    return 0;
}