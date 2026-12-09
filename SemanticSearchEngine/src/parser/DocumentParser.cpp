#include "parser/DocumentParser.h"
#include "parser/BaseParser.h"
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <algorithm>
#include <cctype>
#include <iostream>
#include <chrono>
#include <ctime>
#include <memory>
#include <cstdio>

// 1. TXT & Markdown & Source Code Parser
class PlainTextParser : public BaseParser
{
public:
    std::string extractText(const std::string& filePath) override
    {
        std::ifstream file(filePath, std::ios::binary);
        if (!file.is_open())
        {
            throw std::runtime_error("Could not open file: " + filePath);
        }
        std::stringstream buffer;
        buffer << file.rdbuf();
        return buffer.str();
    }
};

// 2. PDF Parser using pdftotext CLI tool via popen
class PDFParser : public BaseParser
{
public:
    std::string extractText(const std::string& filePath) override
    {
        std::string cmd = "pdftotext \"" + filePath + "\" - 2>/dev/null";
        FILE* pipe = popen(cmd.c_str(), "r");
        if (!pipe)
        {
            return "Error: Could not extract PDF text.";
        }

        char buffer[4096];
        std::string extractedText = "";
        while (fgets(buffer, sizeof(buffer), pipe) != nullptr)
        {
            extractedText += buffer;
        }
        pclose(pipe);

        if (extractedText.empty())
        {
            return "Error: Extracted text is empty.";
        }
        return extractedText;
    }
};

// 3. DOCX Parser using unzip and XML tags parser via popen
class DOCXParser : public BaseParser
{
public:
    std::string extractText(const std::string& filePath) override
    {
        std::string cmd = "unzip -p \"" + filePath + "\" word/document.xml 2>/dev/null";
        FILE* pipe = popen(cmd.c_str(), "r");
        if (!pipe)
        {
            return "Error: Could not extract DOCX text.";
        }

        char buffer[4096];
        std::string xmlContent = "";
        while (fgets(buffer, sizeof(buffer), pipe) != nullptr)
        {
            xmlContent += buffer;
        }
        pclose(pipe);

        // Extract text between <w:t> and </w:t> XML nodes
        std::string text = "";
        size_t pos = 0;
        while (true)
        {
            size_t start = xmlContent.find("<w:t", pos);
            if (start == std::string::npos) break;

            size_t closeTag = xmlContent.find(">", start);
            if (closeTag == std::string::npos) break;

            size_t end = xmlContent.find("</w:t>", closeTag);
            if (end == std::string::npos) break;

            std::string run = xmlContent.substr(closeTag + 1, end - (closeTag + 1));
            text += run + " ";
            pos = end + 6;
        }

        if (text.empty())
        {
            return "Error: Extracted DOCX text is empty.";
        }
        return text;
    }
};

// 4. HTML Parser with tags stripping
class HTMLParser : public BaseParser
{
public:
    std::string extractText(const std::string& filePath) override
    {
        std::ifstream file(filePath, std::ios::binary);
        if (!file.is_open())
        {
            throw std::runtime_error("Could not open HTML file: " + filePath);
        }
        std::stringstream buffer;
        buffer << file.rdbuf();
        std::string rawHtml = buffer.str();

        std::string text = "";
        bool inTag = false;
        for (size_t i = 0; i < rawHtml.length(); ++i)
        {
            if (rawHtml[i] == '<')
            {
                inTag = true;
            }
            else if (rawHtml[i] == '>')
            {
                inTag = false;
                text += " ";
            }
            else if (!inTag)
            {
                text += rawHtml[i];
            }
        }
        return text;
    }
};

// 5. CSV Parser
class CSVParser : public BaseParser
{
public:
    std::string extractText(const std::string& filePath) override
    {
        std::ifstream file(filePath);
        if (!file.is_open())
        {
            throw std::runtime_error("Could not open CSV file: " + filePath);
        }

        std::string line;
        std::string text = "";
        while (std::getline(file, line))
        {
            // Replace commas and semicolons with spaces to create queryable text chunks
            std::replace(line.begin(), line.end(), ',', ' ');
            std::replace(line.begin(), line.end(), ';', ' ');
            text += line + "\n";
        }
        return text;
    }
};


Document DocumentParser::parse(const std::string& filePath)
{
    std::filesystem::path pathObj(filePath);
    std::string ext = pathObj.extension().string();
    std::string title = pathObj.filename().string();

    // Convert extension to lowercase
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return std::tolower(c);
    });

    std::string fileType = "";
    if (!ext.empty() && ext[0] == '.')
    {
        fileType = ext.substr(1);
    }
    else
    {
        fileType = ext;
    }

    // Select parser based on file type
    std::unique_ptr<BaseParser> parser;
    if (ext == ".txt" || ext == ".md" || ext == ".cpp" || ext == ".c" || 
        ext == ".h" || ext == ".hpp" || ext == ".java" || ext == ".py" || 
        ext == ".js" || ext == ".ts" || ext == ".json" || ext == ".xml")
    {
        parser = std::make_unique<PlainTextParser>();
    }
    else if (ext == ".pdf")
    {
        parser = std::make_unique<PDFParser>();
    }
    else if (ext == ".docx")
    {
        parser = std::make_unique<DOCXParser>();
    }
    else if (ext == ".html" || ext == ".htm")
    {
        parser = std::make_unique<HTMLParser>();
    }
    else if (ext == ".csv")
    {
        parser = std::make_unique<CSVParser>();
    }

    std::string content = "";
    if (parser)
    {
        try
        {
            content = parser->extractText(filePath);
        }
        catch (const std::exception& e)
        {
            content = "Error parsing file: " + std::string(e.what());
        }
    }
    else
    {
        content = "Error: Unsupported file format.";
    }

    Document doc(0, title, filePath, fileType, content);

    // Populate metadata fields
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

            if (ext == ".txt" || ext == ".pdf" || ext == ".docx" || ext == ".md" ||
                ext == ".html" || ext == ".htm" || ext == ".csv" ||
                ext == ".cpp" || ext == ".c" || ext == ".h" || ext == ".hpp" ||
                ext == ".java" || ext == ".py" || ext == ".js" || ext == ".ts" ||
                ext == ".json" || ext == ".xml")
            {
                try
                {
                    Document doc = parse(entry.path().string());
                    // Filter empty contents
                    if (!doc.content.empty() && doc.content.rfind("Error", 0) != 0)
                    {
                        doc.id = idCounter++;
                        documents.push_back(doc);
                    }
                }
                catch (const std::exception& e)
                {
                    std::cerr << "Failed to parse: " << entry.path().filename().string() 
                              << " - Reason: " << e.what() << std::endl;
                }
            }
        }
    }

    return documents;
}