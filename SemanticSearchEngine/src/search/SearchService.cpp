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

SearchService::SearchService(Database& db, const VectorIndex& index, const IEmbedder& embedder, SearchOptions options)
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

std::vector<float> SearchService::queryEmbedding(const std::string& query) const
{
    // The model is uncased, so case and spacing do not change the embedding.
    const std::string key = normalizeQuery(query);
    if (auto v = embeddings_.get(key)) return std::move(*v);
    std::vector<float> v = embedder_.embed(key);
    embeddings_.put(key, v);
    return v;
}

std::vector<SearchService::Fused> SearchService::fuseRrf(const std::vector<DocScore>& semantic,
                                                         const std::vector<DocScore>& keyword, int k)
{
    std::unordered_map<long long, Fused> byDoc;
    for (size_t i = 0; i < semantic.size(); ++i)
    {
        Fused& f = byDoc[semantic[i].documentId];
        f.documentId = semantic[i].documentId;
        f.semanticRank = static_cast<int>(i) + 1;
        f.semanticChunk = semantic[i].chunkId;
        f.similarity = semantic[i].score;
        f.score += 1.0 / (k + f.semanticRank);
    }
    for (size_t i = 0; i < keyword.size(); ++i)
    {
        Fused& f = byDoc[keyword[i].documentId];
        f.documentId = keyword[i].documentId;
        f.keywordRank = static_cast<int>(i) + 1;
        f.keywordChunk = keyword[i].chunkId;
        f.keywordScore = keyword[i].score;
        f.score += 1.0 / (k + f.keywordRank);
    }
    std::vector<Fused> out;
    out.reserve(byDoc.size());
    for (auto& [doc, f] : byDoc) out.push_back(f);
    std::sort(out.begin(), out.end(), [](const Fused& a, const Fused& b)
              { return a.score != b.score ? a.score > b.score : a.documentId < b.documentId; });
    return out;
}

SearchResponse SearchService::compute(const SearchRequest& request) const
{
    if (text::trim(request.query).empty())
    {
        if (!request.filter.empty()) return filterOnly(request);
        SearchResponse empty;
        empty.strategy = "empty";
        return empty;
    }

    const size_t needed = static_cast<size_t>(request.offset) + static_cast<size_t>(request.limit);
    std::vector<Fused> ranked;
    std::string strategy;
    switch (request.mode)
    {
        case SearchMode::Semantic:
        {
            Ranking r = semanticRanking(request.query, request.filter, needed);
            ranked = fuseRrf(r.docs, {}, options_.rrfK);
            for (auto& f : ranked) f.score = f.similarity; // rank by cosine
            strategy = r.strategy;
            break;
        }
        case SearchMode::Keyword:
        {
            Ranking r = keywordRanking(request.query, request.filter, needed);
            ranked = fuseRrf({}, r.docs, options_.rrfK);
            for (auto& f : ranked) f.score = f.keywordScore;
            strategy = r.strategy;
            break;
        }
        case SearchMode::Hybrid:
        {
            const size_t depth = std::max(needed, static_cast<size_t>(options_.fusionDepth));
            Ranking sem = semanticRanking(request.query, request.filter, depth);
            Ranking kw = keywordRanking(request.query, request.filter, depth);
            if (sem.docs.size() > depth) sem.docs.resize(depth);
            if (kw.docs.size() > depth) kw.docs.resize(depth);
            ranked = fuseRrf(sem.docs, kw.docs, options_.rrfK);
            strategy =
                "hybrid-rrf(k=" + std::to_string(options_.rrfK) + ") [" + sem.strategy + "] [" + kw.strategy + "]";
            break;
        }
    }

    SearchResponse out;
    out.total = static_cast<long long>(ranked.size());
    out.strategy = strategy;
    if (static_cast<size_t>(request.offset) >= ranked.size()) return out;
    const auto first = ranked.begin() + request.offset;
    const auto last = ranked.begin() + static_cast<long>(std::min(needed, ranked.size()));
    out.hits = materialize(std::vector<Fused>(first, last));
    return out;
}

SearchService::Ranking SearchService::semanticRanking(const std::string& query, const MetadataFilter& filter,
                                                      size_t needed) const
{
    Ranking out;
    const std::vector<float> q = queryEmbedding(query);
    const auto docOf = [&](long long chunkId) { return index_.documentOf(chunkId); };

    if (!filter.empty())
    {
        // Pre-filter: ask PostgreSQL how many chunks match first.
        const long long matching = db_.countFilteredChunks(filter);
        if (matching == 0)
        {
            out.strategy = "semantic:filter-matches-nothing";
            return out;
        }
        if (matching <= options_.prefilterMaxSubset)
        {
            // Small subset: score exactly those chunks and nothing else.
            const std::vector<long long> ids = db_.filteredChunkIds(filter);
            const auto hits = index_.searchSubset(q.data(), static_cast<int>(ids.size()), ids);
            std::vector<std::pair<long long, float>> pairs;
            pairs.reserve(hits.size());
            for (const auto& h : hits) pairs.emplace_back(h.id, h.score);
            out.docs = aggregateByDocument(pairs, docOf);
            out.strategy = "semantic:prefilter subset=" + std::to_string(ids.size());
            return out;
        }
        // Large subset: search the whole index, overfetching in proportion to how
        // selective the filter is, and keep only matching documents.
        const std::unordered_set<long long> allowed = db_.filteredDocumentIds(filter);
        const long long indexSize = std::max<long long>(index_.size(), 1);
        const double selectivity = static_cast<double>(matching) / static_cast<double>(indexSize);
        long long k = std::max<long long>(options_.minCandidateChunks,
                                          static_cast<long long>(static_cast<double>(needed) * 5.0 / selectivity));
        int rounds = 0;
        for (;;)
        {
            ++rounds;
            k = std::min(k, indexSize);
            const auto hits = index_.search(q.data(), static_cast<int>(k));
            std::vector<std::pair<long long, float>> pairs;
            pairs.reserve(hits.size());
            for (const auto& h : hits) pairs.emplace_back(h.id, h.score);
            out.docs = aggregateByDocument(pairs,
                                           [&](long long c)
                                           {
                                               const long long d = index_.documentOf(c);
                                               return allowed.count(d) ? d : -1;
                                           });
            if (out.docs.size() >= needed || k >= indexSize || static_cast<long long>(hits.size()) < k) break;
            k *= 4;
        }
        out.strategy = "semantic:overfetch k=" + std::to_string(k) + " rounds=" + std::to_string(rounds) +
                       " matching=" + std::to_string(matching);
        return out;
    }

    const long long indexSize = std::max<long long>(index_.size(), 1);
    long long k = std::max<long long>(options_.minCandidateChunks, static_cast<long long>(needed) * 5);
    int rounds = 0;
    for (;;)
    {
        ++rounds;
        k = std::min(k, indexSize);
        const auto hits = index_.search(q.data(), static_cast<int>(k));
        std::vector<std::pair<long long, float>> pairs;
        pairs.reserve(hits.size());
        for (const auto& h : hits) pairs.emplace_back(h.id, h.score);
        out.docs = aggregateByDocument(pairs, docOf);
        // Enough documents, or FAISS has nothing more to give.
        if (out.docs.size() >= needed || k >= indexSize || static_cast<long long>(hits.size()) < k) break;
        k *= 4; // many chunks per document: fetch deeper
    }
    out.strategy = "semantic k=" + std::to_string(k) + " rounds=" + std::to_string(rounds);
    return out;
}

SearchService::Ranking SearchService::keywordRanking(const std::string& query, const MetadataFilter& filter,
                                                     size_t needed) const
{
    Ranking out;
    // Chunk-level hits; several chunks of one document collapse into one entry.
    const int chunkLimit = static_cast<int>(std::min<size_t>(needed * 5, 5000));
    const auto hits = db_.keywordSearch(query, filter, std::max(chunkLimit, 50));
    std::unordered_map<long long, long long> docOfChunk;
    std::vector<std::pair<long long, float>> pairs;
    pairs.reserve(hits.size());
    for (const auto& h : hits)
    {
        docOfChunk[h.chunkId] = h.documentId;
        pairs.emplace_back(h.chunkId, h.rank);
    }
    out.docs = aggregateByDocument(pairs, [&](long long c) { return docOfChunk.at(c); });
    out.strategy = "keyword:ts_rank chunks=" + std::to_string(hits.size());
    return out;
}

SearchResponse SearchService::filterOnly(const SearchRequest& request) const
{
    // No text: list matching documents, most recently modified first.
    SearchResponse out;
    const auto docs = db_.listDocuments(request.filter, request.limit, request.offset, &out.total);
    std::vector<long long> ids;
    for (const auto& d : docs) ids.push_back(d.id);
    const auto first = db_.firstChunks(ids);
    for (const auto& d : docs)
    {
        SearchHit h;
        h.document = d;
        if (const auto c = first.find(d.id); c != first.end())
        {
            h.chunkId = c->second.id;
            h.chunkIndex = c->second.chunkIndex;
            h.snippet = utf8::truncate(c->second.content, static_cast<size_t>(options_.snippetBytes));
            if (h.snippet.size() < c->second.content.size()) h.snippet += "...";
        }
        out.hits.push_back(std::move(h));
    }
    out.strategy = "filter-only:recency";
    return out;
}

std::vector<SearchHit> SearchService::materialize(const std::vector<Fused>& page) const
{
    std::vector<long long> chunkIds, docIds;
    for (const auto& f : page)
    {
        chunkIds.push_back(f.semanticChunk >= 0 ? f.semanticChunk : f.keywordChunk);
        docIds.push_back(f.documentId);
    }
    const auto chunks = db_.getChunks(chunkIds);
    const auto documents = db_.getDocuments(docIds);
    std::vector<SearchHit> hits;
    hits.reserve(page.size());
    for (size_t i = 0; i < page.size(); ++i)
    {
        const Fused& f = page[i];
        const auto doc = documents.find(f.documentId);
        if (doc == documents.end()) continue; // deleted while we were searching
        SearchHit h;
        h.document = doc->second;
        h.score = f.score;
        h.similarity = f.similarity;
        h.keywordScore = f.keywordScore;
        h.semanticRank = f.semanticRank;
        h.keywordRank = f.keywordRank;
        h.chunkId = chunkIds[i];
        if (const auto c = chunks.find(chunkIds[i]); c != chunks.end())
        {
            h.chunkIndex = c->second.chunkIndex;
            h.snippet = utf8::truncate(c->second.content, static_cast<size_t>(options_.snippetBytes));
            if (h.snippet.size() < c->second.content.size()) h.snippet += "...";
        }
        hits.push_back(std::move(h));
    }
    return hits;
}
