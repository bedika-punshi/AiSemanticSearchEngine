#pragma once

#include <memory>
#include <string>

#include "indexing/VectorIndex.h"

class Database;

// Loads the vector index from disk if it is valid and in sync with PostgreSQL;
// otherwise rebuilds it from the embeddings stored in the chunks table and saves it.
struct IndexLoadReport
{
    bool rebuilt = false;
    std::string reason;      // why a rebuild was needed (empty if loaded)
    long long generation = 0;
    long long vectors = 0;
    double seconds = 0;
};

std::unique_ptr<VectorIndex> rebuildFromDatabase(Database& db, const VectorIndexOptions& options);

std::unique_ptr<VectorIndex> loadOrRebuild(const std::string& path, const VectorIndexOptions& options, Database& db,
                                           IndexLoadReport* report);
