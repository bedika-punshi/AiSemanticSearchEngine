#pragma once

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "embedding/IEmbedder.h"
#include "utils/Tokenizer.h"

namespace Ort
{
struct Env;
struct Session;
} // namespace Ort

struct EmbeddingOptions
{
    std::size_t maxSeqLen = 256; // includes [CLS] and [SEP]
    std::size_t batchSize = 16;  // texts per ONNX Run() call
    int intraOpThreads = 1;      // 0 = ONNX Runtime default
    int interOpThreads = 1;
    bool padToMaxSeqLen = false; // benchmark-only: emulate the old fixed 256 padding
};

// Sentence embeddings with ONNX Runtime: WordPiece tokenisation, batched
// inference with dynamic padding, attention-masked mean pooling, L2 norm.
//
// Thread safety: one Ort::Session is shared; ONNX Runtime documents that
// concurrent Session::Run calls are safe. The tokenizer is immutable.
class EmbeddingGenerator : public IEmbedder
{
public:
    EmbeddingGenerator();
    ~EmbeddingGenerator() override;

    // Loads the ONNX model and vocabulary. Throws std::runtime_error with details on failure.
    void load(const std::string& modelPath, const std::string& vocabPath, const EmbeddingOptions& options = {});

    bool isLoaded() const { return session_ != nullptr; }
    int dimension() const override { return dimension_; }
    const Tokenizer& tokenizer() const { return tokenizer_; }
    const EmbeddingOptions& options() const { return options_; }

    // Texts are grouped into batches of similar token length (less padding),
    // and each batch is padded only to its own longest sequence.
    std::vector<std::vector<float>> embedBatch(const std::vector<std::string>& texts) const override;

    // Number of ONNX Run() calls made so far (for tests/metrics).
    unsigned long long runCalls() const { return runCalls_.load(); }

private:
    void runBatch(const std::vector<const Tokenizer::Encoding*>& batch,
                  std::vector<std::vector<float>*>& outputs) const;

    std::unique_ptr<Ort::Env> env_;
    std::unique_ptr<Ort::Session> session_;
    Tokenizer tokenizer_;
    EmbeddingOptions options_;
    int dimension_ = 0;
    bool hasTokenTypeIds_ = true;
    std::string outputName_ = "last_hidden_state";
    mutable std::atomic<unsigned long long> runCalls_{0};
};
