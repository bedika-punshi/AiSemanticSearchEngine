#pragma once

// Test doubles shared by the indexing and search tests.
#include <atomic>
#include <cctype>
#include <cmath>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

#include "embedding/IEmbedder.h"
#include "utils/Tokenizer.h"

// Deterministic, thread-safe stand-in for the ONNX model: hashes the text into
// a unit vector. Like the real (uncased) model it ignores case and spacing. Counts calls so tests can prove unchanged
// files are not re-embedded.
class FakeEmbedder : public IEmbedder
{
public:
    static constexpr int kDim = 8;
    int dimension() const override { return kDim; }
    std::vector<std::vector<float>> embedBatch(const std::vector<std::string>& texts) const override
    {
        ++calls;
        texts_ += static_cast<long long>(texts.size());
        std::vector<std::vector<float>> out;
        for (const auto& t : texts)
        {
            std::vector<float> v(kDim, 0.f);
            std::string norm;
            for (unsigned char c : t)
            {
                if (std::isspace(c))
                {
                    if (!norm.empty() && norm.back() != ' ') norm += ' ';
                    continue;
                }
                norm += static_cast<char>(std::tolower(c));
            }
            while (!norm.empty() && norm.back() == ' ') norm.pop_back();
            const size_t h = std::hash<std::string>{}(norm);
            for (int d = 0; d < kDim; ++d) v[d] = static_cast<float>((h >> (d * 7)) & 0x7f) - 63.5f; // never 0
            float n = 0;
            for (float x : v) n += x * x;
            for (float& x : v) x /= std::sqrt(n);
            out.push_back(std::move(v));
        }
        return out;
    }
    mutable std::atomic<int> calls{0};
    mutable std::atomic<long long> texts_{0};
};

inline const Tokenizer& testTokenizer()
{
    static Tokenizer t = []
    {
        Tokenizer tk;
        if (!tk.loadVocab(std::string(SSE_SOURCE_DIR) + "/models/vocab.txt")) throw std::runtime_error("vocab");
        return tk;
    }();
    return t;
}
