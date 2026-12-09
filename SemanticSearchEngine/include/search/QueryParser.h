#pragma once

#include "search/SearchQuery.h"
#include <string>

class QueryParser
{
public:
    SearchQuery parse(const std::string& input);
};
