#include "indexing/IndexStore.h"

#include <chrono>

#include "database/Database.h"
#include "util/Log.h"

std::unique_ptr<VectorIndex> rebuildFromDatabase(Database& db, const VectorIndexOptions& options)
{
    std::vector<long long> ids, docs;
    std::vector<float> vectors;
    const long long expected = db.chunkCount();
    ids.reserve(static_cast<size_t>(expected));
    docs.reserve(static_cast<size_t>(expected));
    vectors.reserve(static_cast<size_t>(expected) * static_cast<size_t>(options.dimension));
    db.forEachEmbedding(options.dimension,
                        [&](long long id, long long doc, const float* v)
                        {
                            ids.push_back(id);
                            docs.push_back(doc);
                            vectors.insert(vectors.end(), v, v + options.dimension);
                        });
    auto index = std::make_unique<VectorIndex>(options);
    index->build(ids, docs, vectors);
    return index;
}

std::unique_ptr<VectorIndex> loadOrRebuild(const std::string& path, const VectorIndexOptions& options, Database& db,
                                           IndexLoadReport* report)
{
    const auto t0 = std::chrono::steady_clock::now();
    IndexLoadReport r;
    // Read the generation before loading: if a writer commits meanwhile, the check
    // below fails and we rebuild, which is safe.
    const long long dbGeneration = db.generation();
    std::unique_ptr<VectorIndex> index;
    try
    {
        long long fileGeneration = -1;
        index = VectorIndex::load(path, options, &fileGeneration);
        if (fileGeneration != dbGeneration)
        {
            r.reason = "index file is stale (generation " + std::to_string(fileGeneration) + ", database " +
                       std::to_string(dbGeneration) + ")";
            index.reset();
        }
        else if (index->size() != db.chunkCount())
        {
            r.reason = "index vector count differs from chunks table";
            index.reset();
        }
    }
    catch (const IndexLoadError& e)
    {
        r.reason = e.what();
    }

    if (!index)
    {
        LOG_WARN("index", "rebuilding vector index from PostgreSQL: " << r.reason);
        const long long gen = db.generation();
        index = rebuildFromDatabase(db, options);
        index->save(path, gen);
        r.rebuilt = true;
        r.generation = gen;
    }
    else
    {
        r.generation = dbGeneration;
    }
    r.vectors = index->size();
    r.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    LOG_INFO("index", (r.rebuilt ? "rebuilt " : "loaded ") << index->describe() << " in " << r.seconds << "s");
    if (report) *report = r;
    return index;
}
