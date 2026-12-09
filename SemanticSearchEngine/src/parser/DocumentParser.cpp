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

Document DocumentParser::parse(const std::string& filePath) const
{
    if (!registry_.isSupported(filePath))
        throw ParseError("unsupported file type '" + ParserRegistry::extensionOf(filePath) + "'");

    const std::string bytes = readFile(filePath);
    ParsedContent pc = parseBytes(bytes, filePath);

    const fs::path p(filePath);
    Document doc(0, pc.title.empty() ? p.filename().string() : pc.title, filePath,
                 ParserRegistry::extensionOf(filePath).substr(1), pc.text);
    if (!pc.author.empty()) doc.author = pc.author;
    doc.fileSize = static_cast<long long>(bytes.size());

    std::error_code ec;
    const auto ftime = fs::last_write_time(p, ec);
    if (!ec)
    {
        const auto sys = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
            ftime - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
        const std::time_t tt = std::chrono::system_clock::to_time_t(sys);
        std::tm tm{};
        gmtime_r(&tt, &tm);
        char buf[32];
        std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm);
        doc.createdAt = buf;
    }
    return doc;
}

std::vector<Document> DocumentParser::parseDirectory(const std::string& directoryPath) const
{
    std::error_code ec;
    if (!fs::is_directory(directoryPath, ec))
        throw std::runtime_error("Not a directory: " + directoryPath);

    std::vector<Document> documents;
    for (const auto& entry : fs::directory_iterator(directoryPath, ec))
    {
        if (!entry.is_regular_file()) continue;
        const std::string path = entry.path().string();
        if (!registry_.isSupported(path))
        {
            LOG_DEBUG("parser", "skip " << path << ": unsupported file type");
            continue;
        }
        try
        {
            documents.push_back(parse(path));
        }
        catch (const std::exception& e)
        {
            LOG_WARN("parser", "skip " << path << ": " << e.what());
        }
    }
    return documents;
}
