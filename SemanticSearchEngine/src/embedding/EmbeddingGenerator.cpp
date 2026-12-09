#include "embedding/EmbeddingGenerator.h"

#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <stdexcept>

EmbeddingGenerator::EmbeddingGenerator() = default;

EmbeddingGenerator::~EmbeddingGenerator() = default;

void EmbeddingGenerator::load(const std::string& modelPath, const std::string& vocabPath,
                              const EmbeddingOptions& options)
{
    if (options.maxSeqLen < 3) throw std::invalid_argument("maxSeqLen must be >= 3");
    if (options.batchSize < 1) throw std::invalid_argument("batchSize must be >= 1");
    options_ = options;

    if (!tokenizer_.loadVocab(vocabPath)) throw std::runtime_error("cannot load vocabulary: " + vocabPath);

    env_ = std::make_unique<Ort::Env>(ORT_LOGGING_LEVEL_WARNING, "sse-embedding");
    Ort::SessionOptions so;
    if (options.intraOpThreads > 0) so.SetIntraOpNumThreads(options.intraOpThreads);
    if (options.interOpThreads > 0) so.SetInterOpNumThreads(options.interOpThreads);
    so.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
    try
    {
        session_ = std::make_unique<Ort::Session>(*env_, modelPath.c_str(), so);
    }
    catch (const Ort::Exception& e)
    {
        throw std::runtime_error("cannot load ONNX model " + modelPath + ": " + e.what());
    }

    // Discover inputs/outputs instead of assuming a fixed signature.
    Ort::AllocatorWithDefaultOptions alloc;
    hasTokenTypeIds_ = false;
    bool hasIds = false, hasMask = false;
    for (size_t i = 0; i < session_->GetInputCount(); ++i)
    {
        const std::string name = session_->GetInputNameAllocated(i, alloc).get();
        if (name == "token_type_ids") hasTokenTypeIds_ = true;
        if (name == "input_ids") hasIds = true;
        if (name == "attention_mask") hasMask = true;
    }
    if (!hasIds || !hasMask) throw std::runtime_error("model must have input_ids and attention_mask inputs");
    outputName_ = session_->GetOutputNameAllocated(0, alloc).get();
    for (size_t i = 0; i < session_->GetOutputCount(); ++i)
    {
        const std::string name = session_->GetOutputNameAllocated(i, alloc).get();
        if (name == "last_hidden_state") outputName_ = name;
    }
    const auto shape = session_->GetOutputTypeInfo(0).GetTensorTypeAndShapeInfo().GetShape();
    dimension_ = shape.size() == 3 && shape[2] > 0 ? static_cast<int>(shape[2]) : 0;
    if (dimension_ == 0)
    {
        // Dynamic hidden size: run once to find it.
        dimension_ = static_cast<int>(embedBatch({"probe"}).front().size());
    }
}

void EmbeddingGenerator::runBatch(const std::vector<const Tokenizer::Encoding*>& batch,
                                  std::vector<std::vector<float>*>& outputs) const
{
    const size_t b = batch.size();
    size_t seq = 0;
    for (const auto* e : batch) seq = std::max(seq, e->inputIds.size());
    if (options_.padToMaxSeqLen) seq = options_.maxSeqLen;

    // Dynamic padding: only up to the longest sequence in this batch.
    std::vector<int64_t> ids(b * seq, tokenizer_.padId());
    std::vector<int64_t> mask(b * seq, 0);
    std::vector<int64_t> types(b * seq, 0);
    for (size_t r = 0; r < b; ++r)
    {
        std::copy(batch[r]->inputIds.begin(), batch[r]->inputIds.end(), ids.begin() + r * seq);
        std::fill_n(mask.begin() + r * seq, batch[r]->inputIds.size(), 1);
    }

    const std::array<int64_t, 2> shape{static_cast<int64_t>(b), static_cast<int64_t>(seq)};
    const Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    std::vector<Ort::Value> inputs;
    std::vector<const char*> names;
    inputs.push_back(Ort::Value::CreateTensor<int64_t>(mem, ids.data(), ids.size(), shape.data(), shape.size()));
    names.push_back("input_ids");
    inputs.push_back(Ort::Value::CreateTensor<int64_t>(mem, mask.data(), mask.size(), shape.data(), shape.size()));
    names.push_back("attention_mask");
    if (hasTokenTypeIds_)
    {
        inputs.push_back(
            Ort::Value::CreateTensor<int64_t>(mem, types.data(), types.size(), shape.data(), shape.size()));
        names.push_back("token_type_ids");
    }
    const char* outName = outputName_.c_str();

    std::vector<Ort::Value> out;
    try
    {
        out = session_->Run(Ort::RunOptions{nullptr}, names.data(), inputs.data(), inputs.size(), &outName, 1);
    }
    catch (const Ort::Exception& e)
    {
        throw std::runtime_error(std::string("ONNX inference failed: ") + e.what());
    }
    runCalls_.fetch_add(1, std::memory_order_relaxed);

    const float* hidden = out[0].GetTensorData<float>();
    const auto oshape = out[0].GetTensorTypeAndShapeInfo().GetShape();
    if (oshape.size() != 3 || static_cast<size_t>(oshape[0]) != b || static_cast<size_t>(oshape[1]) != seq)
        throw std::runtime_error("unexpected ONNX output shape");
    const size_t dim = static_cast<size_t>(oshape[2]);

    for (size_t r = 0; r < b; ++r)
    {
        std::vector<float>& emb = *outputs[r];
        emb.assign(dim, 0.0f);
        const size_t valid = batch[r]->inputIds.size();
        for (size_t t = 0; t < valid; ++t)
        {
            const float* row = hidden + (r * seq + t) * dim;
            for (size_t d = 0; d < dim; ++d) emb[d] += row[d];
        }
        float norm = 0.0f;
        for (size_t d = 0; d < dim; ++d)
        {
            emb[d] /= static_cast<float>(valid);
            norm += emb[d] * emb[d];
        }
        norm = std::sqrt(norm);
        if (norm > 0.0f)
            for (float& v : emb) v /= norm;
    }
}

std::vector<std::vector<float>> EmbeddingGenerator::embedBatch(const std::vector<std::string>& texts) const
{
    if (!session_) throw std::logic_error("EmbeddingGenerator used before load()");
    std::vector<std::vector<float>> results(texts.size());
    if (texts.empty()) return results;

    std::vector<Tokenizer::Encoding> encodings;
    encodings.reserve(texts.size());
    for (const auto& t : texts) encodings.push_back(tokenizer_.encode(t, options_.maxSeqLen));

    // Sort by length so each batch needs little padding.
    std::vector<size_t> order(texts.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(),
                     [&](size_t a, size_t b) { return encodings[a].inputIds.size() < encodings[b].inputIds.size(); });

    for (size_t start = 0; start < order.size(); start += options_.batchSize)
    {
        const size_t end = std::min(order.size(), start + options_.batchSize);
        std::vector<const Tokenizer::Encoding*> batch;
        std::vector<std::vector<float>*> outs;
        for (size_t k = start; k < end; ++k)
        {
            batch.push_back(&encodings[order[k]]);
            outs.push_back(&results[order[k]]);
        }
        runBatch(batch, outs);
    }
    return results;
}
