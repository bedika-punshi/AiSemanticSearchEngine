// Measures embedding throughput/latency of the C++ ONNX Runtime path.
// Prints one JSON object per configuration to stdout.
//
//   embed_bench --model models/model.onnx --vocab models/vocab.txt \
//               --texts texts.txt [--batch-sizes 1,8,16,32] [--intra 1] [--limit 512] [--repeat 3]
//               [--query-latency] [--pad-to-max]
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>

#include "embedding/EmbeddingGenerator.h"

namespace
{
std::vector<int> parseList(const std::string& s)
{
    std::vector<int> out;
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, ',')) out.push_back(std::stoi(item));
    return out;
}

double percentile(std::vector<double> v, double p)
{
    std::sort(v.begin(), v.end());
    const size_t idx = static_cast<size_t>(p * (v.size() - 1) + 0.5);
    return v[std::min(idx, v.size() - 1)];
}
} // namespace

int main(int argc, char** argv)
{
    std::string model = "models/model.onnx", vocab = "models/vocab.txt", textsPath;
    std::vector<int> batchSizes = {1, 8, 16, 32};
    int intra = 1, limit = 512, repeat = 3;
    bool queryLatency = false, padToMax = false;
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        auto next = [&]() -> std::string
        {
            if (i + 1 >= argc) throw std::invalid_argument("missing value for " + a);
            return argv[++i];
        };
        if (a == "--model")
            model = next();
        else if (a == "--vocab")
            vocab = next();
        else if (a == "--texts")
            textsPath = next();
        else if (a == "--batch-sizes")
            batchSizes = parseList(next());
        else if (a == "--intra")
            intra = std::stoi(next());
        else if (a == "--limit")
            limit = std::stoi(next());
        else if (a == "--repeat")
            repeat = std::stoi(next());
        else if (a == "--query-latency")
            queryLatency = true;
        else if (a == "--pad-to-max")
            padToMax = true;
        else
        {
            std::cerr << "unknown argument " << a << "\n";
            return 2;
        }
    }
    std::vector<std::string> texts;
    if (!textsPath.empty())
    {
        std::ifstream in(textsPath);
        std::string line;
        while (std::getline(in, line) && static_cast<int>(texts.size()) < limit)
            if (!line.empty()) texts.push_back(line);
    }
    if (texts.empty())
    {
        std::cerr << "no texts (use --texts FILE with one text per line)\n";
        return 2;
    }

    for (int bs : batchSizes)
    {
        EmbeddingGenerator gen;
        EmbeddingOptions o;
        o.batchSize = static_cast<size_t>(bs);
        o.intraOpThreads = intra;
        o.padToMaxSeqLen = padToMax;
        gen.load(model, vocab, o);
        gen.embedBatch({"warm up"});

        nlohmann::json r;
        r["model"] = model;
        r["batch_size"] = bs;
        r["intra_op_threads"] = intra;
        r["pad_to_max"] = padToMax;
        r["texts"] = texts.size();
        if (queryLatency)
        {
            std::vector<double> ms;
            for (int rep = 0; rep < repeat; ++rep)
                for (const auto& t : texts)
                {
                    const auto t0 = std::chrono::steady_clock::now();
                    gen.embed(t);
                    ms.push_back(
                        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
                }
            r["mode"] = "single_query";
            r["p50_ms"] = percentile(ms, 0.50);
            r["p95_ms"] = percentile(ms, 0.95);
            r["mean_ms"] = std::accumulate(ms.begin(), ms.end(), 0.0) / ms.size();
        }
        else
        {
            double best = 1e300;
            for (int rep = 0; rep < repeat; ++rep)
            {
                const auto t0 = std::chrono::steady_clock::now();
                gen.embedBatch(texts);
                best = std::min(best, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
            }
            r["mode"] = "batch_throughput";
            r["best_seconds"] = best;
            r["texts_per_second"] = texts.size() / best;
        }
        std::cout << r.dump() << std::endl;
    }
    return 0;
}
