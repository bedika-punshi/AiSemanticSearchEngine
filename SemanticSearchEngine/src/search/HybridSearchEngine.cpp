#include "search/HybridSearchEngine.h"
#include <iostream>
#include <unordered_set>
#include <iomanip>
#include <algorithm>

HybridSearchEngine::HybridSearchEngine(
    DocumentIndexer& indexer,
    FaissIndex& faissIndex,
    EmbeddingGenerator& generator,
    DatabaseManager& dbManager
)
    : indexer_(indexer), faissIndex_(faissIndex), generator_(generator), dbManager_(dbManager)
{
}

void HybridSearchEngine::setDbEnabled(bool enabled)
{
    dbEnabled_ = enabled;
}

bool HybridSearchEngine::isDbEnabled() const
{
    return dbEnabled_;
}

std::vector<SearchResult> HybridSearchEngine::search(const SearchQuery& query, int topK)
{
    bool hasFilters = query.author.has_value() || query.category.has_value() ||
                      query.tag.has_value() || query.fileType.has_value();

    // 1. Execute Semantic Search using FAISS
    std::vector<SearchResult> semanticResults;
    if (!query.semanticQuery.empty())
    {
        std::cout << "Executing Semantic Search...\n" << std::endl;

        // Generate embedding for query
        std::vector<float> queryEmbedding = generator_.generateEmbedding(query.semanticQuery);
        if (!queryEmbedding.empty())
        {
            // Search FAISS Index with details
            std::vector<FaissSearchResult> matchedResults = faissIndex_.searchDetailed(queryEmbedding, topK * 2);
            
            for (const auto& faissRes : matchedResults)
            {
                if (faissRes.documentId < 0) continue;

                const Document* doc = indexer_.getDocumentById(faissRes.documentId);
                if (doc)
                {
                    semanticResults.push_back({
                        faissRes.documentId,
                        faissRes.faissVectorId,
                        doc->title,
                        doc->filePath,
                        doc->fileType,
                        faissRes.distance, // Cosine similarity
                        doc->content.substr(0, 150) + "..."
                    });
                }
            }
        }
    }

    // 2. Execute Metadata Filtering using PostgreSQL
    std::unordered_set<int> filteredDocIds;
    bool hasFilterMatches = false;

    if (hasFilters && dbEnabled_)
    {
        std::cout << "Executing Metadata Filter...\n" << std::endl;
        
        auto intersectFilters = [&](const std::vector<int>& matchIds) {
            if (!hasFilterMatches)
            {
                filteredDocIds.insert(matchIds.begin(), matchIds.end());
                hasFilterMatches = true;
            }
            else
            {
                std::unordered_set<int> intersected;
                for (int id : matchIds)
                {
                    if (filteredDocIds.find(id) != filteredDocIds.end())
                    {
                        intersected.insert(id);
                    }
                }
                filteredDocIds = std::move(intersected);
            }
        };

        if (query.author.has_value())
        {
            intersectFilters(dbManager_.filterByAuthor(query.author.value()));
        }
        if (query.category.has_value())
        {
            intersectFilters(dbManager_.filterByCategory(query.category.value()));
        }
        if (query.tag.has_value())
        {
            intersectFilters(dbManager_.filterByTag(query.tag.value()));
        }
        if (query.fileType.has_value())
        {
            intersectFilters(dbManager_.filterByFileType(query.fileType.value()));
        }
    }
    else if (hasFilters && !dbEnabled_)
    {
        std::cout << "Warning: PostgreSQL is unavailable. Running semantic search only.\n" << std::endl;
    }

    // 3. Merging Results
    std::cout << "Merging Results...\n" << std::endl;

    std::vector<SearchResult> finalResults;

    if (hasFilters && dbEnabled_)
    {
        if (query.semanticQuery.empty())
        {
            // Only metadata filters: Return PostgreSQL matches directly
            for (int docId : filteredDocIds)
            {
                const Document* doc = indexer_.getDocumentById(docId);
                if (doc)
                {
                    finalResults.push_back({
                        docId,
                        -1,
                        doc->title,
                        doc->filePath,
                        doc->fileType,
                        1.0f, // Default similarity
                        doc->content.substr(0, 150) + "..."
                    });
                }
            }
        }
        else
        {
            // Hybrid: Filter semantic results with PostgreSQL matches
            for (const auto& res : semanticResults)
            {
                if (filteredDocIds.find(res.documentId) != filteredDocIds.end())
                {
                    finalResults.push_back(res);
                }
            }
        }
    }
    else
    {
        // No filters or DB disabled: Return raw semantic results
        finalResults = std::move(semanticResults);
    }

    // Sort descending by similarity
    std::sort(finalResults.begin(), finalResults.end(), [](const SearchResult& a, const SearchResult& b) {
        return a.similarity > b.similarity;
    });

    // Limit to topK
    if (static_cast<int>(finalResults.size()) > topK)
    {
        finalResults.resize(topK);
    }

    return finalResults;
}

void HybridSearchEngine::printResults(const std::vector<SearchResult>& results)
{
    if (results.empty())
    {
        std::cout << "No relevant documents found." << std::endl;
        return;
    }

    std::cout << "Top Results\n" << std::endl;
    for (size_t i = 0; i < results.size(); ++i)
    {
        std::cout << "Rank #" << (i + 1) << "\n" << std::endl;
        std::cout << results[i].title << "\n" << std::endl;
        std::cout << "Similarity:\n" << std::fixed << std::setprecision(2) << results[i].similarity << "\n" << std::endl;
        std::cout << "------------------------" << std::endl;
    }
}
