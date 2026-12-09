#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "parser/IParser.h"

// Maps lower-case file extensions to parsers. Build it once at start-up;
// after that it is read-only and safe to share between threads.
class ParserRegistry
{
public:
    // Registers a parser for every extension it reports. Later registrations win.
    void registerParser(std::shared_ptr<const IParser> parser);

    // nullptr if the extension is not supported. Extension may include the dot, any case.
    const IParser* find(const std::string& extension) const;

    // Convenience: looks up by the path's extension.
    const IParser* forPath(const std::string& path) const;

    bool isSupported(const std::string& path) const { return forPath(path) != nullptr; }

    // Sorted list of supported extensions.
    std::vector<std::string> supportedExtensions() const;

    // Registry with every built-in parser. PDF is included only if built with PDFium.
    static ParserRegistry withDefaults();

    // Lower-cased extension of a path including the dot, e.g. ".md".
    static std::string extensionOf(const std::string& path);

private:
    std::vector<std::shared_ptr<const IParser>> owned_;
    std::unordered_map<std::string, const IParser*> byExtension_;
};
