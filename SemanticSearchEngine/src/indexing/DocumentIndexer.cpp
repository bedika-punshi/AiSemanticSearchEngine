#include "indexing/DocumentIndexer.h"

bool DocumentIndexer::addDocument(Document doc)
{
    // Prevent duplicates by checking if filePath is already registered
    if (indexedPaths_.count(doc.filePath) > 0)
    {
        return false;
    }

    // Assign a unique sequential ID
    doc.id = nextId_++;

    // Track path and save index mapping
    indexedPaths_.insert(doc.filePath);
    idToIndexMap_[doc.id] = documents_.size();
    documents_.push_back(doc);

    return true;
}

void DocumentIndexer::addDocuments(const std::vector<Document>& docs)
{
    for (const auto& doc : docs)
    {
        addDocument(doc);
    }
}

const Document* DocumentIndexer::getDocumentById(int id) const
{
    auto it = idToIndexMap_.find(id);
    if (it != idToIndexMap_.end())
    {
        return &documents_[it->second];
    }
    return nullptr;
}

const std::vector<Document>& DocumentIndexer::getAllDocuments() const
{
    return documents_;
}

size_t DocumentIndexer::documentCount() const
{
    return documents_.size();
}

void DocumentIndexer::clear()
{
    documents_.clear();
    indexedPaths_.clear();
    idToIndexMap_.clear();
    nextId_ = 1;
}
