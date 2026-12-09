#include "search/SearchService.h"

#include <cctype>
#include <stdexcept>
#include <unordered_set>

#include "embedding/IEmbedder.h"
#include "indexing/VectorIndex.h"
#include "util/Text.h"
#include "util/Utf8.h"

SearchMode parseSearchMode(const std::string& s)
{
    const std::string m = text::toLower(s);
    if (m == "hybrid") return SearchMode::Hybrid;
    if (m == "semantic") return SearchMode::Semantic;
    if (m == "keyword") return SearchMode::Keyword;
    throw std::invalid_argument("mode must be hybrid, semantic or keyword");
}

const char* toString(SearchMode m)
{
    switch (m)
    {
        case SearchMode::Hybrid: return "hybrid";
        case SearchMode::Semantic: return "semantic";
        case SearchMode::Keyword: return "keyword";
    }
    return "?";
}

SearchService::SearchService(Database& db, const VectorIndex& index, const IEmbedder& embedder,
                             SearchOptions options)
    : db_(db), index_(index), embedder_(embedder), options_(options),
      results_(options.resultCacheCapacity, options.resultCacheTtl),
      embeddings_(options.embeddingCacheCapacity, options.embeddingCacheTtl)
{
}

std::string SearchService::normalizeQuery(const std::string& q)
{
    std::string out;
    bool space = false;
    for (unsigned char c : text::toLower(text::trim(q)))
    {
        if (std::isspace(c))
        {
            space = true;
            continue;
        }
        if (space && !out.empty()) out += ' ';
        space = false;
        out += static_cast<char>(c);
    }
    return out;
}

std::string SearchService::cacheKey(const SearchRequest& r)
{
    return std::string(toString(r.mode)) + '\x1f' + normalizeQuery(r.query) + '\x1f' + r.filter.cacheKey() + '\x1f' +
           std::to_string(r.limit) + '\x1f' + std::to_string(r.offset);
}

SearchResponse SearchService::search(const SearchRequest& request) const
{
    if (request.limit < 1) throw std::invalid_argument("limit must be >= 1");
    if (request.offset < 0) throw std::invalid_argument("offset must be >= 0");
    if (!request.useCache) return compute(request);

    const std::string key = cacheKey(request);
    if (auto hit = results_.get(key))
    {
        hit->cached = true;
        return std::move(*hit);
    }
    // Read the epoch first: if the index changes while we compute, the result is
    // returned but not cached.
    const auto epoch = results_.epoch();
    SearchResponse res = compute(request);
    results_.put(key, res, epoch);
    return res;
}

SearchResponse SearchService::compute(const SearchRequest& request) const { return semantic(request); }

std::vector<float> SearchService::queryEmbedding(const std::string& query) const
{
    // The model is uncased, so case and spacing do not change the embedding.
    const std::string key = normalizeQuery(query);
    if (auto v = embeddings_.get(key)) return std::move(*v);
    std::vector<float> v = embedder_.embed(key);
    embeddings_.put(key, v);
    return v;
}

SearchResponse SearchService::semantic(const SearchRequest& request) const
{
    SearchResponse out;
    if (text::trim(request.query).empty())
    {
        out.strategy = "empty";
        return out;
    }
    const std::vector<float> q = queryEmbedding(request.query);

    // Post-filter: rank chunks with FAISS, then keep documents matching the filter.
    std::unordered_set<long long> allowed;
    const bool filtered = !request.filter.empty();
    if (filtered)
    {
        allowed = db_.filteredDocumentIds(request.filter);
        if (allowed.empty())
        {
            out.strategy = "semantic:filter-matches-nothing";
            return out;
        }
    }

    const size_t needed = static_cast<size_t>(request.offset) + static_cast<size_t>(request.limit);
    const long long indexSize = index_.size();
    long long k = std::max<long long>(options_.minCandidateChunks, static_cast<long long>(needed) * 5);
    std::vector<DocScore> docs;
    int rounds = 0;
    for (;;)
    {
        ++rounds;
        k = std::min(k, std::max<long long>(indexSize, 1));
        const auto hits = index_.search(q.data(), static_cast<int>(k));
        std::vector<std::pair<long long, float>> pairs;
        pairs.reserve(hits.size());
        for (const auto& h : hits) pairs.emplace_back(h.id, h.score);
        docs = aggregateByDocument(pairs, [&](long long chunkId) {
            const long long d = index_.documentOf(chunkId);
            return (filtered && !allowed.count(d)) ? -1 : d;
        });
        // Enough documents, or FAISS has nothing more to give.
        if (docs.size() >= needed || static_cast<long long>(hits.size()) < k || k >= indexSize) break;
        k *= 4; // many chunks per document or a selective filter: overfetch more
    }

    out.total = static_cast<long long>(docs.size());
    out.strategy = std::string(filtered ? "semantic+postfilter" : "semantic") + " k=" + std::to_string(k) +
                   " rounds=" + std::to_string(rounds);
    if (static_cast<size_t>(request.offset) >= docs.size()) return out;
    const auto first = docs.begin() + request.offset;
    const auto last = docs.begin() + static_cast<long>(std::min(needed, docs.size()));
    out.hits = materialize(std::vector<DocScore>(first, last));
    return out;
}

std::vector<SearchHit> SearchService::materialize(const std::vector<DocScore>& page) const
{
    std::vector<long long> chunkIds, docIds;
    for (const auto& d : page)
    {
        chunkIds.push_back(d.chunkId);
        docIds.push_back(d.documentId);
    }
    const auto chunks = db_.getChunks(chunkIds);
    const auto documents = db_.getDocuments(docIds);
    std::vector<SearchHit> hits;
    hits.reserve(page.size());
    for (const auto& d : page)
    {
        const auto doc = documents.find(d.documentId);
        if (doc == documents.end()) continue; // deleted while we were searching
        SearchHit h;
        h.document = doc->second;
        h.score = d.score;
        h.similarity = d.score;
        h.chunkId = d.chunkId;
        if (const auto c = chunks.find(d.chunkId); c != chunks.end())
        {
            h.chunkIndex = c->second.chunkIndex;
            h.snippet = utf8::truncate(c->second.content, static_cast<size_t>(options_.snippetBytes));
            if (h.snippet.size() < c->second.content.size()) h.snippet += "...";
        }
        hits.push_back(std::move(h));
    }
    return hits;
}
