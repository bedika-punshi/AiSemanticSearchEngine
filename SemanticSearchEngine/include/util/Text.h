#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace text
{
// CRLF/CR -> LF, tabs/NBSP -> space, trims every line, collapses runs of spaces,
// and collapses 2+ blank lines into one blank line (paragraph separator).
std::string normalizeWhitespace(std::string_view s);

// Decodes HTML/XML character references: &amp; &#39; &#x27; and common named entities.
// Unknown named entities are left unchanged.
std::string decodeEntities(std::string_view s);

std::string toLower(std::string_view s);
std::string trim(std::string_view s);
bool startsWithIgnoreCase(std::string_view s, std::string_view prefix);
std::vector<std::string> split(std::string_view s, char sep);
} // namespace text
