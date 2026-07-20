#pragma once

#include <string>
#include <vector>
#include "models/Document.h"
#include "indexing/DocumentIndexer.h"
#include "indexing/FaissIndex.h"
#include "embedding/EmbeddingGenerator.h"

struct SearchResult
{
    int documentId;
    int faissVectorId;
    std::string title;
    std::string filePath;
    std::string fileType;
    float similarity; // Cosine similarity
    std::string snippet; // Document preview snippet
};

class SearchEngine
{
public:
    SearchEngine(DocumentIndexer& indexer, FaissIndex& faissIndex, EmbeddingGenerator& generator);
    ~SearchEngine() = default;

    // Performs any necessary search engine initialization.
    void initialize();

    // Configure the similarity threshold below which documents are skipped
    void setSimilarityThreshold(float threshold);
    float getSimilarityThreshold() const;

    // Performs semantic search on user query and returns topK matching documents.
    std::vector<SearchResult> search(
        const std::string& query,
        int topK = 5);

    // Prints ranked results to the console.
    void printResults(
        const std::vector<SearchResult>& results);

private:
    DocumentIndexer& indexer_;
    FaissIndex& faissIndex_;
    EmbeddingGenerator& generator_;
    float similarityThreshold_ = 0.25f; // Default threshold for semantic relevance
};