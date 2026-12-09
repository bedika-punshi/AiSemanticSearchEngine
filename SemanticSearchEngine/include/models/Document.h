#pragma once

#include <string>

class Document
{
public:
    int id;
    std::string title;
    std::string filePath;
    std::string fileType;
    std::string content;

    // Metadata fields for database persistence
    std::string author;
    std::string category;
    std::string tags;
    long long fileSize = 0;
    std::string createdAt;
    std::string checksum;

    Document();

    Document(
        int id,
        const std::string& title,
        const std::string& filePath,
        const std::string& fileType,
        const std::string& content
    );
};