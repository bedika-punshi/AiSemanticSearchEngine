#pragma once

#include <vector>
#include <string>
#include <memory>
#include "models/Document.h"

// Forward declaration of faiss::Index to avoid leaking faiss headers to client code
namespace faiss {
    struct Index;
}

struct FaissSearchResult
{
    int faissVectorId;
    int documentId;
    float distance;
};

#include <mutex>

class FaissIndex
{
public:
    FaissIndex();
    ~FaissIndex();

    // Initialize the FAISS index with the specified embedding dimension.
    // Returns true on success.
    bool initialize(int embeddingDimension);

    // Adds a single document embedding.
    // Maps the FAISS internal vector ID (0-indexed) to the provided document ID.
    bool addDocumentEmbedding(
        int documentId,
        const std::vector<float>& embedding);

    // Adds multiple document embeddings and maps their IDs.
    void addDocumentEmbeddings(
        const std::vector<Document>& documents,
        const std::vector<std::vector<float>>& embeddings);

    // Searches the index for the topK closest documents.
    // Returns a vector of document IDs.
    std::vector<int> search(
        const std::vector<float>& queryEmbedding,
        int topK);

    // Searches the index and returns detailed results including scores and vector IDs.
    std::vector<FaissSearchResult> searchDetailed(
        const std::vector<float>& queryEmbedding,
        int topK);

    // Returns the total number of vectors in the index.
    int totalVectors() const;

    // Saves the FAISS index and the document ID map to files.
    void saveIndex(const std::string& filePath);

    // Loads the FAISS index and the document ID map from files.
    void loadIndex(const std::string& filePath);

    // Removes the mapping for a document by setting its mapping value to -1
    void removeDocumentMapping(int documentId);

private:
    std::unique_ptr<faiss::Index> index_;
    int dimension_ = 0;
    
    // Mapping from FAISS vector ID (0-indexed position) to original Document ID
    std::vector<int> vectorIdToDocId_;
    mutable std::mutex mutex_;
};