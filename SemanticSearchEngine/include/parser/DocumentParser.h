#pragma once

#include <string>
#include <vector>

#include "models/Document.h"
#include "parser/IParser.h"
#include "parser/ParserRegistry.h"

// Reads files from disk and turns them into Documents using a ParserRegistry.
class DocumentParser
{
public:
    explicit DocumentParser(const ParserRegistry& registry, long long maxFileBytes = 50LL * 1024 * 1024);

    // Reads and parses one file. Throws ParseError with the skip reason
    // (unsupported extension, too large, unreadable, corrupt, empty...).
    Document parse(const std::string& filePath) const;

    // Parses bytes already read from filePath (used by the indexer, which also hashes them).
    ParsedContent parseBytes(const std::string& bytes, const std::string& filePath) const;

    // Reads a file into memory, enforcing the size limit. Throws ParseError.
    std::string readFile(const std::string& filePath) const;

    // Parses every supported file directly inside directoryPath. Files that fail
    // are skipped and the reason is logged; this never throws for a single bad file.
    std::vector<Document> parseDirectory(const std::string& directoryPath) const;

    const ParserRegistry& registry() const { return registry_; }

private:
    const ParserRegistry& registry_;
    long long maxFileBytes_;
};
