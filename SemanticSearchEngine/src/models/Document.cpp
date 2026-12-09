#include "models/Document.h"

Document::Document()
{
    id = 0;
    author = "Unknown";
    category = "General";
    tags = "";
    fileSize = 0;
    createdAt = "";
    checksum = "";
}

Document::Document(
    int id,
    const std::string& title,
    const std::string& filePath,
    const std::string& fileType,
    const std::string& content
)
{
    this->id = id;
    this->title = title;
    this->filePath = filePath;
    this->fileType = fileType;
    this->content = content;
    this->author = "Unknown";
    this->category = "General";
    this->tags = "";
    this->fileSize = 0;
    this->createdAt = "";
    this->checksum = "";
}