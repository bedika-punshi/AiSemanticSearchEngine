#include "search/SearchEngine.h"
#include <iostream>
#include <iomanip>
#include <cmath>
#include <algorithm>

SearchEngine::SearchEngine(DocumentIndexer& indexer, FaissIndex& faissIndex, EmbeddingGenerator& generator)
    : indexer_(indexer), faissIndex_(faissIndex), generator_(generator)
{
}

void SearchEngine::initialize()
{
    std::cout << "Semantic Search Engine pipeline ready." << std::endl;
}

void SearchEngine::setSimilarityThreshold(float threshold)
{
    similarityThreshold_ = threshold;
    std::cout << "Similarity threshold set to: " << similarityThreshold_ << std::endl;
}

float SearchEngine::getSimilarityThreshold() const
{
    return similarityThreshold_;
}

std::vector<SearchResult> SearchEngine::search(const std::string& query, int topK)
{
    // Handle empty query edge case
    if (query.empty())
    {
        std::cout << "Warning: Empty query provided." << std::endl;
        return {};
    }

    // Handle empty index edge case
    if (faissIndex_.totalVectors() == 0)
    {
        std::cout << "Warning: Search index is empty." << std::endl;
        return {};
    }

    // 1. Generate semantic embedding for the query string
    std::vector<float> queryEmbedding = generator_.generateEmbedding(query);
    if (queryEmbedding.empty())
    {
        std::cerr << "Error: Failed to generate query embedding." << std::endl;
        return {};
    }

    // 2. Perform search in the FAISS index (returns Cosine Similarity scores directly via IndexFlatIP)
    std::vector<FaissSearchResult> faissResults = faissIndex_.searchDetailed(queryEmbedding, topK);

    std::vector<SearchResult> results;
    results.reserve(faissResults.size());

    // 3. Map results back to original documents and filter by similarity threshold
    for (const auto& fRes : faissResults)
    {
        // For IndexFlatIP, distance is actually the raw inner product (Cosine Similarity)
        float similarity = fRes.distance;
        
        // Clip similarity score to [0.0, 1.0]
        similarity = std::clamp(similarity, 0.0f, 1.0f);

        // Apply relevance threshold
        if (similarity < similarityThreshold_)
        {
            continue;
        }

        const Document* doc = indexer_.getDocumentById(fRes.documentId);
        if (doc)
        {
            // Extract document content preview snippet (first 150-200 characters)
            std::string snippet = doc->content;
            if (snippet.length() > 150)
            {
                snippet = snippet.substr(0, 150) + "...";
            }

            results.push_back({
                fRes.documentId,
                fRes.faissVectorId,
                doc->title,
                doc->filePath,
                doc->fileType,
                similarity,
                snippet
            });
        }
    }

    // Sort ranked results by similarity descending (highest first)
    std::sort(results.begin(), results.end(), [](const SearchResult& a, const SearchResult& b) {
        return a.similarity > b.similarity;
    });

    return results;
}

void SearchEngine::printResults(const std::vector<SearchResult>& results)
{
    if (results.empty())
    {
        std::cout << "No relevant documents found." << std::endl;
        return;
    }

    std::cout << "\nTop " << results.size() << " Results\n" << std::endl;

    for (size_t i = 0; i < results.size(); ++i)
    {
        const auto& res = results[i];
        std::cout << "Rank #" << (i + 1) << std::endl;
        std::cout << "Document ID: " << res.documentId << std::endl;
        std::cout << "Title:       " << res.title << std::endl;
        std::cout << "File Path:   " << res.filePath << std::endl;
        std::cout << "Similarity:  " << std::fixed << std::setprecision(2) << res.similarity << std::endl;
        std::cout << "\nSnippet:" << std::endl;
        std::cout << res.snippet << std::endl;
        std::cout << "----------------------------------------" << std::endl;
    }
}