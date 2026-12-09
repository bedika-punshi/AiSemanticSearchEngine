#include "indexing/Metadata.h"

#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>

#include "parser/ParserRegistry.h"
#include "util/Text.h"

namespace fs = std::filesystem;

bool isSidecarPath(const std::string& path)
{
    const std::string suffix = ".meta.json";
    return path.size() >= suffix.size() && path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::string sidecarPathFor(const std::string& path) { return path + ".meta.json"; }

DocumentMeta resolveMetadata(const std::string& path, const std::string& root, const ParsedContent& parsed)
{
    DocumentMeta m;
    const fs::path p(path);
    m.fileType = ParserRegistry::extensionOf(path);
    if (!m.fileType.empty()) m.fileType.erase(0, 1);
    m.title = parsed.title.empty() ? p.filename().string() : parsed.title;
    if (!parsed.author.empty()) m.author = parsed.author;

    std::error_code ec;
    const fs::path rel = fs::relative(p, root, ec);
    if (!ec && !rel.empty() && rel.begin() != rel.end())
    {
        auto it = rel.begin();
        const std::string first = it->string();
        if (++it != rel.end() && first != "..") m.category = first; // file is inside a sub-directory
    }

    const std::string sidecar = sidecarPathFor(path);
    if (fs::is_regular_file(sidecar, ec))
    {
        std::ifstream in(sidecar);
        std::stringstream ss;
        ss << in.rdbuf();
        nlohmann::json j;
        try
        {
            j = nlohmann::json::parse(ss.str());
        }
        catch (const std::exception& e)
        {
            throw std::runtime_error("invalid metadata sidecar " + sidecar + ": " + e.what());
        }
        auto str = [&j](const char* key, std::string& out)
        {
            if (j.contains(key) && j[key].is_string() && !text::trim(j[key].get<std::string>()).empty())
                out = text::trim(j[key].get<std::string>());
        };
        str("title", m.title);
        str("author", m.author);
        str("category", m.category);
        if (j.contains("tags"))
        {
            if (j["tags"].is_array())
            {
                for (const auto& t : j["tags"])
                    if (t.is_string()) m.tags.push_back(t.get<std::string>());
            }
            else if (j["tags"].is_string())
            {
                for (auto& t : text::split(j["tags"].get<std::string>(), ','))
                    if (!text::trim(t).empty()) m.tags.push_back(text::trim(t));
            }
        }
    }
    return m;
}
