#include "indexing/RecallBenchmark.h"

#include <algorithm>
#include <chrono>
#include <unordered_set>

#include "indexing/IndexStore.h"
#include "metrics/Metrics.h"

namespace
{
using Clock = std::chrono::steady_clock;

RecallPoint run(const VectorIndex& index, const std::vector<std::vector<long long>>& truth,
                const std::vector<std::vector<float>>& queries, int k)
{
    RecallPoint p;
    p.k = k;
    p.queries = static_cast<long long>(queries.size());
    p.vectors = index.size();
    std::vector<double> ms;
    ms.reserve(queries.size());
    double recallSum = 0;
    for (size_t i = 0; i < queries.size(); ++i)
    {
        const auto t0 = Clock::now();
        const auto hits = index.search(queries[i].data(), k);
        ms.push_back(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
        if (truth[i].empty()) continue;
        const std::unordered_set<long long> exact(truth[i].begin(), truth[i].end());
        size_t found = 0;
        for (const auto& h : hits) found += exact.count(h.id);
        recallSum += static_cast<double>(found) / static_cast<double>(exact.size());
    }
    p.recall = queries.empty() ? 0 : recallSum / static_cast<double>(queries.size());
    double sum = 0;
    for (double m : ms) sum += m;
    p.meanMs = ms.empty() ? 0 : sum / static_cast<double>(ms.size());
    std::sort(ms.begin(), ms.end());
    p.p50Ms = Metrics::percentile(ms, 0.5);
    p.p99Ms = Metrics::percentile(ms, 0.99);
    return p;
}
} // namespace

std::vector<RecallPoint> measureRecall(Database& db, const VectorIndexOptions& base,
                                       const std::vector<std::vector<float>>& queries, int k, const RecallSweep& sweep)
{
    std::vector<RecallPoint> out;

    VectorIndexOptions flatOpts = base;
    flatOpts.type = IndexType::Flat;
    auto t0 = Clock::now();
    auto flat = rebuildFromDatabase(db, flatOpts);
    const double flatBuild = std::chrono::duration<double>(Clock::now() - t0).count();
    std::vector<std::vector<long long>> truth;
    truth.reserve(queries.size());
    for (const auto& q : queries)
    {
        std::vector<long long> ids;
        for (const auto& h : flat->search(q.data(), k)) ids.push_back(h.id);
        truth.push_back(std::move(ids));
    }
    RecallPoint fp = run(*flat, truth, queries, k);
    fp.index = "flat";
    fp.params = "exact";
    fp.buildSeconds = flatBuild;
    out.push_back(fp);

    for (IndexType type : {IndexType::HNSW, IndexType::IVF})
    {
        VectorIndexOptions o = base;
        o.type = type;
        t0 = Clock::now();
        auto ann = rebuildFromDatabase(db, o);
        const double build = std::chrono::duration<double>(Clock::now() - t0).count();
        const std::vector<int>& values = type == IndexType::HNSW ? sweep.hnswEfSearch : sweep.ivfNprobe;
        for (int v : values)
        {
            if (type == IndexType::HNSW)
                ann->setSearchParameters(v, o.ivfNprobe);
            else
                ann->setSearchParameters(o.hnswEfSearch, v);
            RecallPoint p = run(*ann, truth, queries, k);
            p.index = toString(type);
            p.params = type == IndexType::HNSW ? "M=" + std::to_string(o.hnswM) +
                                                     " efConstruction=" + std::to_string(o.hnswEfConstruction) +
                                                     " efSearch=" + std::to_string(v)
                                               : "nlist=" + std::to_string(o.ivfNlist) + " nprobe=" + std::to_string(v);
            p.buildSeconds = build;
            out.push_back(p);
        }
    }
    return out;
}
