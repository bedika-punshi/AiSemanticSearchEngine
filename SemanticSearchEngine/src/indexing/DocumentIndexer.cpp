#include "indexing/DocumentIndexer.h"

bool DocumentIndexer::addDocument(Document doc)
{
    std::lock_guard<std::mutex> lock(mutex_);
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
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& doc : docs)
    {
        if (indexedPaths_.count(doc.filePath) > 0)
        {
            continue;
        }
        Document mutableDoc = doc;
        mutableDoc.id = nextId_++;
        indexedPaths_.insert(mutableDoc.filePath);
        idToIndexMap_[mutableDoc.id] = documents_.size();
        documents_.push_back(mutableDoc);
    }
}

const Document* DocumentIndexer::getDocumentById(int id) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = idToIndexMap_.find(id);
    if (it != idToIndexMap_.end())
    {
        return &documents_[it->second];
    }
    return nullptr;
}

const std::vector<Document>& DocumentIndexer::getAllDocuments() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return documents_;
}

size_t DocumentIndexer::documentCount() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return documents_.size();
}

bool DocumentIndexer::removeDocument(int id)
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = idToIndexMap_.find(id);
    if (it == idToIndexMap_.end()) return false;

    size_t index = it->second;
    std::string path = documents_[index].filePath;
    indexedPaths_.erase(path);

    if (index < documents_.size() - 1)
    {
        documents_[index] = std::move(documents_.back());
        idToIndexMap_[documents_[index].id] = index;
    }
    documents_.pop_back();
    idToIndexMap_.erase(id);
    return true;
}

void DocumentIndexer::clear()
{
    std::lock_guard<std::mutex> lock(mutex_);
    documents_.clear();
    indexedPaths_.clear();
    idToIndexMap_.clear();
    nextId_ = 1;
}
