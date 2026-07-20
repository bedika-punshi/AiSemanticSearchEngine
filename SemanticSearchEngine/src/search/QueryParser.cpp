#include "search/QueryParser.h"
#include <sstream>
#include <algorithm>
#include <cctype>
#include <vector>

// Helper to convert a string to lowercase
static std::string toLower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return std::tolower(c);
    });
    return s;
}

SearchQuery QueryParser::parse(const std::string& input)
{
    SearchQuery query;
    std::stringstream ss(input);
    std::string token;
    std::vector<std::string> semanticTokens;

    while (ss >> token)
    {
        size_t colonPos = token.find(':');
        // A valid filter must have a ':' and have a prefix length > 0
        if (colonPos != std::string::npos && colonPos > 0)
        {
            std::string prefix = toLower(token.substr(0, colonPos));
            std::string value = token.substr(colonPos + 1);

            // Ensure the value is not empty to be processed as a filter
            if (!value.empty())
            {
                if (prefix == "author")
                {
                    query.author = value;
                    continue;
                }
                else if (prefix == "category")
                {
                    query.category = value;
                    continue;
                }
                else if (prefix == "tag")
                {
                    query.tag = value;
                    continue;
                }
                else if (prefix == "type")
                {
                    query.fileType = value;
                    continue;
                }
            }
        }

        // If it's not a recognized metadata filter, it's part of the semantic query
        semanticTokens.push_back(token);
    }

    // Reconstruct the semantic query string by joining tokens with spaces
    std::string semanticStr = "";
    for (size_t i = 0; i < semanticTokens.size(); ++i)
    {
        semanticStr += semanticTokens[i];
        if (i < semanticTokens.size() - 1)
        {
            semanticStr += " ";
        }
    }
    query.semanticQuery = semanticStr;

    return query;
}
