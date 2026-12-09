#include "parser/DocumentParser.h"

#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>

#include "util/Log.h"

namespace fs = std::filesystem;

DocumentParser::DocumentParser(const ParserRegistry& registry, long long maxFileBytes)
    : registry_(registry), maxFileBytes_(maxFileBytes)
{
}

std::string DocumentParser::readFile(const std::string& filePath) const
{
    std::error_code ec;
    const auto size = fs::file_size(filePath, ec);
    if (ec) throw ParseError("cannot stat file: " + ec.message());
    if (static_cast<long long>(size) > maxFileBytes_)
        throw ParseError("file too large (" + std::to_string(size) + " bytes > limit " +
                         std::to_string(maxFileBytes_) + ")");
    std::ifstream in(filePath, std::ios::binary);
    if (!in) throw ParseError("cannot open file for reading");
    std::string bytes(static_cast<std::size_t>(size), '\0');
    in.read(bytes.data(), static_cast<std::streamsize>(size));
    if (in.gcount() != static_cast<std::streamsize>(size)) throw ParseError("short read (file changed while reading?)");
    return bytes;
}

ParsedContent DocumentParser::parseBytes(const std::string& bytes, const std::string& filePath) const
{
    const IParser* parser = registry_.forPath(filePath);
    if (!parser) throw ParseError("unsupported file type '" + ParserRegistry::extensionOf(filePath) + "'");
    try
    {
        return parser->parse(bytes, filePath);
    }
    catch (const ParseError&)
    {
        throw;
    }
    catch (const std::exception& e)
    {
        // Any library exception is a parse failure for this file only.
        throw ParseError(parser->name() + " parser failed: " + e.what());
    }
}

ParsedContent DocumentParser::parse(const std::string& filePath) const
{
    if (!registry_.isSupported(filePath))
        throw ParseError("unsupported file type '" + ParserRegistry::extensionOf(filePath) + "'");
    return parseBytes(readFile(filePath), filePath);
}
