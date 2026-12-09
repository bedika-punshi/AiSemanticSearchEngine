#pragma once

#include <stdexcept>
#include <string>
#include <vector>

// Text and optional metadata extracted from one file.
struct ParsedContent
{
    std::string text;   // UTF-8, readable plain text
    std::string title;  // empty if the format has no title
    std::string author; // empty if the format has no author
};

// Thrown when a file cannot be parsed (corrupt, binary, empty, unsupported...).
// The message is the human-readable skip reason that gets logged.
class ParseError : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

// A parser converts raw file bytes into plain text.
// Implementations must be safe to call concurrently from several threads.
class IParser
{
public:
    virtual ~IParser() = default;

    // Short identifier used in logs ("markdown", "pdf", ...).
    virtual std::string name() const = 0;

    // Lower-case extensions including the dot (".md").
    virtual std::vector<std::string> extensions() const = 0;

    // bytes: entire file content. fileName: used for messages and headers only.
    virtual ParsedContent parse(const std::string& bytes, const std::string& fileName) const = 0;
};
