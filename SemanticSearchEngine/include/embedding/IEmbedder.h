#pragma once

#include <string>
#include <vector>

// Produces L2-normalised sentence embeddings. Implementations must allow
// concurrent calls from several threads.
class IEmbedder
{
public:
    virtual ~IEmbedder() = default;

    virtual int dimension() const = 0;

    // One embedding per input text, in input order.
    virtual std::vector<std::vector<float>> embedBatch(const std::vector<std::string>& texts) const = 0;

    std::vector<float> embed(const std::string& text) const
    {
        auto out = embedBatch({text});
        return out.empty() ? std::vector<float>{} : std::move(out.front());
    }
};
