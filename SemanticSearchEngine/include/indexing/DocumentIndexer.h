#pragma once

#include <vector>
#include <string>
#include <unordered_set>
#include <unordered_map>
#include <mutex>
#include "models/Document.h"

class DocumentIndexer
{
public:
    DocumentIndexer() = default;

    // Adds a single document to the index.
    // If the document is a duplicate (by filePath), it returns false and is not added.
    // If successful, assigns a unique ID internally and returns true.
    bool addDocument(Document doc);

    // Adds multiple documents to the index, skipping duplicates.
    void addDocuments(const std::vector<Document>& docs);

    // Returns a pointer to the document with the given ID.
    // Returns nullptr if not found.
    const Document* getDocumentById(int id) const;

    // Returns a list of all indexed documents.
    const std::vector<Document>& getAllDocuments() const;

    // Removes a single document from the index.
    bool removeDocument(int id);

    // Returns the total number of indexed documents.
    size_t documentCount() const;

    // Clears the indexer's state.
    void clear();

private:
    std::vector<Document> documents_;
    std::unordered_set<std::string> indexedPaths_;
    std::unordered_map<int, size_t> idToIndexMap_; // Maps document ID to its position in the documents_ vector
    int nextId_ = 1;
    mutable std::mutex mutex_;
};
