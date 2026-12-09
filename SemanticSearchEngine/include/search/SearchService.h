#pragma once

#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

#include "cache/LruCache.h"
#include "database/Database.h"

class IEmbedder;
class VectorIndex;

enum class SearchMode
{
    Hybrid,
    Semantic,
    Keyword
};
SearchMode parseSearchMode(const std::string& s); // throws std::invalid_argument
const char* toString(SearchMode m);

struct SearchRequest
{
    std::string query; // free text; may be empty when only filters are given
    MetadataFilter filter;
    int limit = 10;
    int offset = 0;
    SearchMode mode = SearchMode::Hybrid;
    bool useCache = true; // false: bypass the result cache (benchmarks: "cold" queries)
};

struct SearchHit
{
    DocumentRecord document;
    double score = 0;        // ranking score: RRF (hybrid), cosine (semantic), ts_rank (keyword), 0 (filter-only)
    double similarity = 0;   // cosine similarity of the best semantic chunk (0 if not in the semantic list)
    double keywordScore = 0; // ts_rank of the best keyword chunk (0 if not in the keyword list)
    int semanticRank = 0;    // 1-based rank in the semantic list, 0 = absent
    int keywordRank = 0;     // 1-based rank in the keyword list, 0 = absent
    long long chunkId = -1;
    int chunkIndex = -1;
    std::string snippet; // best-matching chunk, truncated
};

struct SearchResponse
{
    std::vector<SearchHit> hits; // the requested page
    long long total = 0;         // documents ranked (see README: a lower bound for semantic search)
    std::string strategy;        // how the results were produced, for debugging/metrics
    bool cached = false;         // served from the result cache
};

struct SearchOptions
{
    int minCandidateChunks = 50; // first FAISS k
    int snippetBytes = 300;
    std::size_t resultCacheCapacity = 1024; // 0 disables
    std::chrono::milliseconds resultCacheTtl{std::chrono::minutes(5)};
    std::size_t embeddingCacheCapacity = 4096; // 0 disables
    std::chrono::milliseconds embeddingCacheTtl{std::chrono::hours(1)};
    long long prefilterMaxSubset = 20000; // filtered chunk count up to which we score the subset exactly
    int rrfK = 60;                        // reciprocal rank fusion constant
    int fusionDepth = 100;                // documents taken from each list before fusing
};

// Chunk-level retrieval with document-level results: every document is scored by
// its best chunk, and that chunk is returned as the snippet.
class SearchService
{
public:
    SearchService(Database& db, const VectorIndex& index, const IEmbedder& embedder, SearchOptions options = {});

    SearchResponse search(const SearchRequest& request) const;

    // Drops all cached results; called whenever the indexed data changes.
    void invalidateResults() const { results_.clear(); }
    CacheStats resultCacheStats() const { return results_.stats(); }
    CacheStats embeddingCacheStats() const { return embeddings_.stats(); }

    // Cache key: lower-cased, whitespace-collapsed query + filters + mode + page.
    static std::string normalizeQuery(const std::string& q);
    static std::string cacheKey(const SearchRequest& r);

    // Helpers shared by the rankings (exposed for tests).
    struct DocScore
    {
        long long documentId = 0;
        long long chunkId = 0;
        float score = 0;
    };
    struct Fused
    {
        long long documentId = 0;
        double score = 0;
        int semanticRank = 0, keywordRank = 0;
        long long semanticChunk = -1, keywordChunk = -1;
        float similarity = 0, keywordScore = 0;
    };
    // Reciprocal rank fusion: score(d) = sum over lists of 1 / (k + rank(d)).
    static std::vector<Fused> fuseRrf(const std::vector<DocScore>& semantic, const std::vector<DocScore>& keyword,
                                      int k);
    // Groups chunk hits by document, keeping the best chunk per document, in
    // descending score order. `docOf` maps chunk id -> document id (-1 = unknown).
    template <typename DocOf>
    static std::vector<DocScore> aggregateByDocument(const std::vector<std::pair<long long, float>>& chunkHits,
                                                     DocOf&& docOf);

private:
    struct Ranking
    {
        std::vector<DocScore> docs; // best chunk per document, best first
        std::string strategy;
    };
    SearchResponse compute(const SearchRequest& request) const;
    SearchResponse filterOnly(const SearchRequest& request) const;
    std::vector<float> queryEmbedding(const std::string& query) const;
    Ranking semanticRanking(const std::string& query, const MetadataFilter& filter, size_t needed) const;
    Ranking keywordRanking(const std::string& query, const MetadataFilter& filter, size_t needed) const;
    std::vector<SearchHit> materialize(const std::vector<Fused>& page) const;

    Database& db_;
    const VectorIndex& index_;
    const IEmbedder& embedder_;
    SearchOptions options_;
    mutable LruCache<std::string, SearchResponse> results_;
    mutable LruCache<std::string, std::vector<float>> embeddings_;
};

template <typename DocOf>
std::vector<SearchService::DocScore>
SearchService::aggregateByDocument(const std::vector<std::pair<long long, float>>& chunkHits, DocOf&& docOf)
{
    std::unordered_map<long long, DocScore> best;
    for (const auto& [chunkId, score] : chunkHits)
    {
        const long long doc = docOf(chunkId);
        if (doc < 0) continue;
        auto [it, inserted] = best.try_emplace(doc, DocScore{doc, chunkId, score});
        if (!inserted && score > it->second.score) it->second = DocScore{doc, chunkId, score};
    }
    std::vector<DocScore> out;
    out.reserve(best.size());
    for (auto& [doc, s] : best) out.push_back(s);
    std::sort(out.begin(), out.end(), [](const DocScore& a, const DocScore& b)
              { return a.score != b.score ? a.score > b.score : a.documentId < b.documentId; });
    return out;
}
