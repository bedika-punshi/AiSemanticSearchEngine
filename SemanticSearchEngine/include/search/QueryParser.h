#pragma once

#include <string>
#include "search/SearchQuery.h"

class QueryParser
{
public:
    SearchQuery parse(const std::string& input);
};
