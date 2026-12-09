#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace utf8
{
// Appends the UTF-8 encoding of a code point (invalid code points become U+FFFD).
void append(std::string& out, char32_t cp);

// Decodes UTF-8 into code points. Invalid sequences become U+FFFD.
std::vector<char32_t> decode(std::string_view s);

// Encodes code points into UTF-8.
std::string encode(const std::vector<char32_t>& cps);

// Returns a copy where every invalid UTF-8 sequence is replaced by U+FFFD.
std::string sanitize(std::string_view s);

// True if the whole string is well-formed UTF-8.
bool isValid(std::string_view s);

// Converts UTF-16LE (as produced by PDFium) to UTF-8. Stops at a NUL code unit.
std::string fromUtf16le(const unsigned short* data, std::size_t units);

// Heuristic for binary content: NUL bytes in the first 8 KiB.
bool looksBinary(std::string_view s);

// Removes a leading UTF-8 byte-order mark.
std::string_view stripBom(std::string_view s);

// Truncates to at most maxBytes without splitting a multi-byte sequence.
std::string truncate(const std::string& s, std::size_t maxBytes);
} // namespace utf8
