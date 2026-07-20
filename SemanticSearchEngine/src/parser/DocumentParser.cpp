#include "parser/DocumentParser.h"
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <algorithm>
#include <cctype>
#include <iostream>
#include <chrono>
#include <ctime>

Document DocumentParser::parse(const std::string& filePath)
{
    std::filesystem::path pathObj(filePath);
    std::string ext = pathObj.extension().string();
    std::string title = pathObj.filename().string();

    // Convert extension to lowercase (e.g., .TXT -> .txt)
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return std::tolower(c);
    });

    // Remove leading dot for fileType (e.g., ".txt" -> "txt")
    std::string fileType = "";
    if (!ext.empty() && ext[0] == '.')
    {
        fileType = ext.substr(1);
    }
    else
    {
        fileType = ext;
    }

    Document doc;
    if (ext == ".txt")
    {
        // parseTXT throws std::runtime_error if file cannot be opened
        std::string content = parseTXT(filePath);
        doc = Document(0, title, filePath, fileType, content);
    }
    else
    {
        // Return a Document indicating unsupported file format
        doc = Document(0, title, filePath, fileType, "Error: Unsupported file format.");
    }

    // Populate database metadata fields
    try
    {
        doc.fileSize = static_cast<long long>(std::filesystem::file_size(pathObj));
    }
    catch (...)
    {
        doc.fileSize = 0;
    }

    try
    {
        auto ftime = std::filesystem::last_write_time(pathObj);
        auto sctime = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
            ftime - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now()
        );
        std::time_t tt = std::chrono::system_clock::to_time_t(sctime);
        char timeStr[100];
        std::strftime(timeStr, sizeof(timeStr), "%Y-%m-%d %H:%M:%S", std::localtime(&tt));
        doc.createdAt = std::string(timeStr);
    }
    catch (...)
    {
        std::time_t now = std::time(nullptr);
        char timeStr[100];
        std::strftime(timeStr, sizeof(timeStr), "%Y-%m-%d %H:%M:%S", std::localtime(&now));
        doc.createdAt = std::string(timeStr);
    }

    doc.author = "Unknown";
    doc.category = "General";
    doc.tags = "";

    return doc;
}

std::vector<Document> DocumentParser::parseDirectory(const std::string& directoryPath)
{
    std::vector<Document> documents;
    int idCounter = 1;

    if (!std::filesystem::exists(directoryPath) || !std::filesystem::is_directory(directoryPath))
    {
        throw std::runtime_error("Error: Directory does not exist or is not a directory: " + directoryPath);
    }

    for (const auto& entry : std::filesystem::directory_iterator(directoryPath))
    {
        if (entry.is_regular_file())
        {
            std::string ext = entry.path().extension().string();
            // Convert to lowercase
            for (auto& c : ext) c = std::tolower(c);

            if (ext == ".txt")
            {
                try
                {
                    Document doc = parse(entry.path().string());
                    doc.id = idCounter++;
                    documents.push_back(doc);
                }
                catch (const std::exception& e)
                {
                    std::cerr << "Failed to parse: " << entry.path().filename().string() 
                              << " - Reason: " << e.what() << std::endl;
                }
            }
            else
            {
                std::cout << "[Skipped] Unsupported file type: " << entry.path().filename().string() << std::endl;
            }
        }
    }

    return documents;
}

std::string DocumentParser::parseTXT(const std::string& filePath)
{
    std::ifstream file(filePath);

    if (!file.is_open())
    {
        throw std::runtime_error("Error: Could not open or find file: " + filePath);
    }

    std::stringstream buffer;
    buffer << file.rdbuf();
    file.close();

    return buffer.str();
}