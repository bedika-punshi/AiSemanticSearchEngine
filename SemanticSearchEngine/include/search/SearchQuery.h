#pragma once

#include <optional>
#include <string>

struct SearchQuery
{
    std::string semanticQuery;

    std::optional<std::string> author;
    std::optional<std::string> category;
    std::optional<std::string> tag;
    std::optional<std::string> fileType;
};
