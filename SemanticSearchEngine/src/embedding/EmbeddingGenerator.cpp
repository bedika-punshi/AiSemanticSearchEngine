#include "embedding/EmbeddingGenerator.h"
#include <iostream>
#include <numeric>
#include <cmath>

EmbeddingGenerator::EmbeddingGenerator()
    : isModelLoaded_(false)
{
}

bool EmbeddingGenerator::loadModel(const std::string& modelPath, const std::string& vocabPath)
{
    try
    {
        // Initialize ONNX Runtime Env
        env_ = std::make_unique<Ort::Env>(ORT_LOGGING_LEVEL_WARNING, "EmbeddingGenerator");

        // Session Options
        Ort::SessionOptions sessionOptions;
        sessionOptions.SetIntraOpNumThreads(1);
        sessionOptions.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);

        // Load Session
        session_ = std::make_unique<Ort::Session>(*env_, modelPath.c_str(), sessionOptions);

        // Load Vocab in Tokenizer
        if (!tokenizer_.loadVocab(vocabPath))
        {
            std::cerr << "Error: Failed to load vocabulary file: " << vocabPath << std::endl;
            return false;
        }

        isModelLoaded_ = true;
        return true;
    }
    catch (const std::exception& e)
    {
        std::cerr << "Error: Failed to load ONNX model: " << e.what() << std::endl;
        return false;
    }
}

std::vector<float> EmbeddingGenerator::generateEmbedding(const std::string& text)
{
    if (!isModelLoaded_)
    {
        std::cerr << "Error: Model not loaded." << std::endl;
        return {};
    }

    size_t maxLength = 256;
    std::vector<int64_t> inputIds;
    std::vector<int64_t> attentionMask;
    std::vector<int64_t> tokenTypeIds;

    // 1. Tokenize the input text, then pad to maxLength
    Tokenizer::Encoding enc = tokenizer_.encode(text, maxLength);
    inputIds = std::move(enc.inputIds);
    attentionMask = std::move(enc.attentionMask);
    tokenTypeIds = std::move(enc.tokenTypeIds);
    inputIds.resize(maxLength, tokenizer_.padId());
    attentionMask.resize(maxLength, 0);
    tokenTypeIds.resize(maxLength, 0);

    // 2. Prepare ONNX Runtime input tensors
    std::vector<int64_t> inputShape = {1, static_cast<int64_t>(maxLength)};
    Ort::MemoryInfo memoryInfo = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);

    Ort::Value inputIdsTensor = Ort::Value::CreateTensor<int64_t>(
        memoryInfo, inputIds.data(), inputIds.size(), inputShape.data(), inputShape.size());

    Ort::Value attentionMaskTensor = Ort::Value::CreateTensor<int64_t>(
        memoryInfo, attentionMask.data(), attentionMask.size(), inputShape.data(), inputShape.size());

    Ort::Value tokenTypeIdsTensor = Ort::Value::CreateTensor<int64_t>(
        memoryInfo, tokenTypeIds.data(), tokenTypeIds.size(), inputShape.data(), inputShape.size());

    // 3. Collect inputs and execute
    std::vector<Ort::Value> inputTensors;
    inputTensors.push_back(std::move(inputIdsTensor));
    inputTensors.push_back(std::move(attentionMaskTensor));
    inputTensors.push_back(std::move(tokenTypeIdsTensor));

    // Input/output names expected by Sentence Transformers MiniLM ONNX
    const char* inputNames[] = {"input_ids", "attention_mask", "token_type_ids"};
    const char* outputNames[] = {"last_hidden_state"};

    try
    {
        auto outputTensors = session_->Run(
            Ort::RunOptions{nullptr},
            inputNames,
            inputTensors.data(),
            inputTensors.size(),
            outputNames,
            1
        );

        // 4. Retrieve outputs and perform mean pooling
        Ort::Value& outputTensor = outputTensors[0];
        float* rawData = outputTensor.GetTensorMutableData<float>();
        auto tensorInfo = outputTensor.GetTensorTypeAndShapeInfo();
        auto shape = tensorInfo.GetShape();

        // Shape is expected to be [batch_size, sequence_length, hidden_dim] -> [1, 256, 384]
        int64_t seqLen = shape[1];
        int64_t hiddenDim = shape[2];

        std::vector<float> meanEmbedding(hiddenDim, 0.0f);
        float validTokenCount = 0.0f;

        for (int64_t i = 0; i < seqLen; ++i)
        {
            float maskValue = static_cast<float>(attentionMask[i]);
            if (maskValue > 0.0f)
            {
                validTokenCount += 1.0f;
                for (int64_t d = 0; d < hiddenDim; ++d)
                {
                    size_t flatIndex = i * hiddenDim + d;
                    meanEmbedding[d] += rawData[flatIndex];
                }
            }
        }

        // Divide by active tokens to get mean
        if (validTokenCount > 0.0f)
        {
            for (int64_t d = 0; d < hiddenDim; ++d)
            {
                meanEmbedding[d] /= validTokenCount;
            }
        }

        // 5. L2 Normalization
        float l2Norm = 0.0f;
        for (float val : meanEmbedding)
        {
            l2Norm += val * val;
        }
        l2Norm = std::sqrt(l2Norm);

        if (l2Norm > 0.0f)
        {
            for (int64_t d = 0; d < hiddenDim; ++d)
            {
                meanEmbedding[d] /= l2Norm;
            }
        }

        return meanEmbedding;
    }
    catch (const std::exception& e)
    {
        std::cerr << "Error: ONNX inference failed: " << e.what() << std::endl;
        return {};
    }
}

std::vector<std::vector<float>> EmbeddingGenerator::generateEmbeddings(
    const std::vector<Document>& documents)
{
    std::vector<std::vector<float>> results;
    results.reserve(documents.size());
    for (const auto& doc : documents)
    {
        results.push_back(generateEmbedding(doc.content));
    }
    return results;
}