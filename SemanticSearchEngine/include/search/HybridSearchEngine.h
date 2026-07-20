#pragma once

#include <vector>
#include <string>
#include "search/SearchQuery.h"
#include "search/SearchEngine.h" // Reuses SearchResult struct
#include "indexing/DocumentIndexer.h"
#include "indexing/FaissIndex.h"
#include "embedding/EmbeddingGenerator.h"
#include "database/DatabaseManager.h"

class HybridSearchEngine
{
public:
    HybridSearchEngine(
        DocumentIndexer& indexer,
        FaissIndex& faissIndex,
        EmbeddingGenerator& generator,
        DatabaseManager& dbManager
    );

    std::vector<SearchResult> search(const SearchQuery& query, int topK = 5);

    void printResults(const std::vector<SearchResult>& results);

    void setDbEnabled(bool enabled);
    bool isDbEnabled() const;

private:
    DocumentIndexer& indexer_;
    FaissIndex& faissIndex_;
    EmbeddingGenerator& generator_;
    DatabaseManager& dbManager_;
    bool dbEnabled_ = false;
};
