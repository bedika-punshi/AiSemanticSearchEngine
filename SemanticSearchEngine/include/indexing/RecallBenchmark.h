#pragma once

#include <string>
#include <vector>

#include "indexing/VectorIndex.h"

class Database;

// Measures how many of the exact (Flat) top-k chunk ids an approximate index
// returns, for the vectors currently stored in PostgreSQL.
struct RecallPoint
{
    std::string index;  // "flat", "hnsw", "ivf"
    std::string params; // e.g. "M=32 efSearch=64"
    int k = 10;
    double recall = 0;  // mean over queries of |ANN top-k ∩ exact top-k| / |exact top-k|
    double meanMs = 0, p50Ms = 0, p99Ms = 0; // single-threaded search latency
    double buildSeconds = 0;
    long long vectors = 0;
    long long queries = 0;
};

struct RecallSweep
{
    std::vector<int> hnswEfSearch = {16, 32, 64, 128, 256};
    std::vector<int> ivfNprobe = {1, 4, 8, 16, 32};
};

std::vector<RecallPoint> measureRecall(Database& db, const VectorIndexOptions& base,
                                       const std::vector<std::vector<float>>& queries, int k,
                                       const RecallSweep& sweep);
