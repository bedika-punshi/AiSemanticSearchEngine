#pragma once

#include <string>
#include <vector>
#include "models/Document.h"

class DocumentParser
{
public:
    Document parse(const std::string& filePath);
    std::vector<Document> parseDirectory(const std::string& directoryPath);

private:
    std::string parseTXT(const std::string& filePath);
};