#pragma once

#include <string>
#include <vector>
#include <memory>
#include "models/Document.h"
#include "utils/Tokenizer.h"
#include <onnxruntime_cxx_api.h>

class EmbeddingGenerator
{
public:
    EmbeddingGenerator();
    ~EmbeddingGenerator() = default;

    // Load the model and vocabulary. Returns true if successful.
    bool loadModel(const std::string& modelPath, const std::string& vocabPath);

    // Generate embedding for a single text string.
    std::vector<float> generateEmbedding(const std::string& text);

    // Generate embeddings for all documents.
    std::vector<std::vector<float>> generateEmbeddings(
        const std::vector<Document>& documents);

private:
    std::unique_ptr<Ort::Env> env_;
    std::unique_ptr<Ort::Session> session_;
    Tokenizer tokenizer_;
    bool isModelLoaded_ = false;
};