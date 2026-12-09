#pragma once

#include <string>

class BaseParser
{
public:
    virtual ~BaseParser() = default;
    
    // Pure virtual method to extract text from a file.
    virtual std::string extractText(const std::string& filePath) = 0;
};
