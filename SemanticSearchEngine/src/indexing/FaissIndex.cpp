#include "indexing/FaissIndex.h"
#include <faiss/IndexFlat.h>
#include <faiss/index_io.h>
#include <stdexcept>
#include <fstream>
#include <iostream>
#include <algorithm>

FaissIndex::FaissIndex() = default;

FaissIndex::~FaissIndex() = default;

bool FaissIndex::initialize(int embeddingDimension)
{
    std::lock_guard<std::mutex> lock(mutex_);
    dimension_ = embeddingDimension;
    // IndexFlatIP compares inner products (equivalent to Cosine Similarity for normalized vectors)
    index_ = std::make_unique<faiss::IndexFlatIP>(dimension_);
    vectorIdToDocId_.clear();
    std::cout << "FAISS Index initialized with dimension: " << dimension_ << " using Inner Product (Cosine Similarity)" << std::endl;
    return true;
}

bool FaissIndex::addDocumentEmbedding(int documentId, const std::vector<float>& embedding)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!index_)
    {
        std::cerr << "Error: FAISS index is not initialized." << std::endl;
        return false;
    }

    if (embedding.size() != static_cast<size_t>(dimension_))
    {
        std::cerr << "Error: Embedding dimension mismatch. Expected: " << dimension_ 
                  << ", Got: " << embedding.size() << std::endl;
        return false;
    }

    // Add embedding to the FAISS index
    index_->add(1, embedding.data());

    // Map internal FAISS ID (which is the insertion order index) to the document ID
    vectorIdToDocId_.push_back(documentId);

    std::cout << "Indexed document ID: " << documentId 
              << " at vector ID: " << (vectorIdToDocId_.size() - 1) << std::endl;

    return true;
}

void FaissIndex::addDocumentEmbeddings(
    const std::vector<Document>& documents,
    const std::vector<std::vector<float>>& embeddings)
{
    if (documents.size() != embeddings.size())
    {
        throw std::runtime_error("Error: Documents and embeddings count mismatch.");
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (!index_) return;

    for (size_t i = 0; i < documents.size(); ++i)
    {
        index_->add(1, embeddings[i].data());
        vectorIdToDocId_.push_back(documents[i].id);
    }
}

std::vector<int> FaissIndex::search(const std::vector<float>& queryEmbedding, int topK)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!index_)
    {
        std::cerr << "Error: FAISS index is not initialized." << std::endl;
        return {};
    }

    if (queryEmbedding.size() != static_cast<size_t>(dimension_))
    {
        std::cerr << "Error: Query embedding dimension mismatch." << std::endl;
        return {};
    }

    int ntotal = static_cast<int>(index_->ntotal);
    if (ntotal == 0)
    {
        return {};
    }

    int actualK = std::min(topK, ntotal);
    std::vector<float> distances(actualK);
    std::vector<faiss::idx_t> indices(actualK);

    index_->search(1, queryEmbedding.data(), actualK, distances.data(), indices.data());

    std::vector<int> resultDocIds;
    resultDocIds.reserve(actualK);

    for (int i = 0; i < actualK; ++i)
    {
        faiss::idx_t idx = indices[i];
        if (idx >= 0 && idx < static_cast<faiss::idx_t>(vectorIdToDocId_.size()))
        {
            resultDocIds.push_back(vectorIdToDocId_[idx]);
        }
    }

    return resultDocIds;
}

std::vector<FaissSearchResult> FaissIndex::searchDetailed(const std::vector<float>& queryEmbedding, int topK)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!index_)
    {
        std::cerr << "Error: FAISS index is not initialized." << std::endl;
        return {};
    }

    if (queryEmbedding.size() != static_cast<size_t>(dimension_))
    {
        std::cerr << "Error: Query embedding dimension mismatch." << std::endl;
        return {};
    }

    int ntotal = static_cast<int>(index_->ntotal);
    if (ntotal == 0)
    {
        return {};
    }

    int actualK = std::min(topK, ntotal);
    std::vector<float> distances(actualK);
    std::vector<faiss::idx_t> indices(actualK);

    index_->search(1, queryEmbedding.data(), actualK, distances.data(), indices.data());

    std::vector<FaissSearchResult> results;
    results.reserve(actualK);

    for (int i = 0; i < actualK; ++i)
    {
        faiss::idx_t idx = indices[i];
        if (idx >= 0 && idx < static_cast<faiss::idx_t>(vectorIdToDocId_.size()))
        {
            results.push_back({
                static_cast<int>(idx),
                vectorIdToDocId_[idx],
                distances[i]
            });
        }
    }

    return results;
}

int FaissIndex::totalVectors() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!index_) return 0;
    return static_cast<int>(index_->ntotal);
}

void FaissIndex::saveIndex(const std::string& filePath)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!index_)
    {
        throw std::runtime_error("Error: Cannot save uninitialized FAISS index.");
    }

    // Save FAISS raw index
    faiss::write_index(index_.get(), filePath.c_str());

    // Save metadata ID mapping to a separate .map binary file
    std::string mapPath = filePath + ".map";
    std::ofstream mapFile(mapPath, std::ios::binary);
    if (!mapFile.is_open())
    {
        throw std::runtime_error("Error: Failed to open map file for saving: " + mapPath);
    }

    size_t size = vectorIdToDocId_.size();
    mapFile.write(reinterpret_cast<const char*>(&size), sizeof(size));

    if (size > 0)
    {
        mapFile.write(reinterpret_cast<const char*>(vectorIdToDocId_.data()), size * sizeof(int));
    }
    mapFile.close();
    std::cout << "Successfully saved FAISS index to: " << filePath << std::endl;
}

void FaissIndex::loadIndex(const std::string& filePath)
{
    std::lock_guard<std::mutex> lock(mutex_);
    // Load FAISS raw index
    faiss::Index* rawIndex = faiss::read_index(filePath.c_str());
    if (!rawIndex)
    {
        throw std::runtime_error("Error: Failed to read FAISS index from: " + filePath);
    }
    index_.reset(rawIndex);
    dimension_ = index_->d;

    // Load metadata ID mapping
    std::string mapPath = filePath + ".map";
    std::ifstream mapFile(mapPath, std::ios::binary);
    if (!mapFile.is_open())
    {
        throw std::runtime_error("Error: Failed to open map file for loading: " + mapPath);
    }

    size_t size = 0;
    mapFile.read(reinterpret_cast<char*>(&size), sizeof(size));

    vectorIdToDocId_.resize(size);
    if (size > 0)
    {
        mapFile.read(reinterpret_cast<char*>(vectorIdToDocId_.data()), size * sizeof(int));
    }
    mapFile.close();
    std::cout << "Successfully loaded FAISS index from: " << filePath << std::endl;
}

void FaissIndex::removeDocumentMapping(int documentId)
{
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& mappedId : vectorIdToDocId_)
    {
        if (mappedId == documentId)
        {
            mappedId = -1;
        }
    }
}