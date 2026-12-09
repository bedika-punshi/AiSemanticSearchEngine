#include "parser/ParserRegistry.h"

#include <algorithm>
#include <cctype>
#include <filesystem>

#include "parser/Parsers.h"

void ParserRegistry::registerParser(std::shared_ptr<const IParser> parser)
{
    for (std::string ext : parser->extensions())
    {
        if (!ext.empty() && ext[0] != '.') ext = "." + ext;
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
        byExtension_[ext] = parser.get();
    }
    owned_.push_back(std::move(parser));
}

const IParser* ParserRegistry::find(const std::string& extension) const
{
    std::string ext = extension;
    if (!ext.empty() && ext[0] != '.') ext = "." + ext;
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
    auto it = byExtension_.find(ext);
    return it == byExtension_.end() ? nullptr : it->second;
}

const IParser* ParserRegistry::forPath(const std::string& path) const { return find(extensionOf(path)); }

std::vector<std::string> ParserRegistry::supportedExtensions() const
{
    std::vector<std::string> out;
    out.reserve(byExtension_.size());
    for (const auto& [ext, _] : byExtension_) out.push_back(ext);
    std::sort(out.begin(), out.end());
    return out;
}

std::string ParserRegistry::extensionOf(const std::string& path)
{
    std::string ext = std::filesystem::path(path).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
    return ext;
}

ParserRegistry ParserRegistry::withDefaults()
{
    ParserRegistry r;
    r.registerParser(std::make_shared<PlainTextParser>());
    r.registerParser(std::make_shared<MarkdownParser>());
    r.registerParser(std::make_shared<CsvParser>());
    r.registerParser(std::make_shared<HtmlParser>());
    r.registerParser(std::make_shared<SourceCodeParser>());
    r.registerParser(std::make_shared<DocxParser>());
#ifdef SSE_HAVE_PDFIUM
    r.registerParser(std::make_shared<PdfParser>());
#endif
    return r;
}
