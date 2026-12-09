#include <zip.h>

#include <memory>
#include <pugixml.hpp>

#include "parser/Parsers.h"
#include "util/Text.h"

namespace
{
constexpr zip_uint64_t kMaxXmlBytes = 64ULL * 1024 * 1024; // zip-bomb guard

struct ZipCloser
{
    void operator()(zip_t* z) const { zip_discard(z); }
};

// Reads one archive entry fully. Returns false if the entry does not exist.
bool readEntry(zip_t* archive, const char* name, std::string& out)
{
    zip_stat_t st;
    zip_stat_init(&st);
    if (zip_stat(archive, name, 0, &st) != 0) return false;
    if (!(st.valid & ZIP_STAT_SIZE)) throw ParseError(std::string("DOCX entry has unknown size: ") + name);
    if (st.size > kMaxXmlBytes) throw ParseError(std::string("DOCX entry too large: ") + name);
    zip_file_t* f = zip_fopen(archive, name, 0);
    if (!f) throw ParseError(std::string("cannot open DOCX entry: ") + name);
    out.resize(static_cast<std::size_t>(st.size));
    const zip_int64_t got = zip_fread(f, out.data(), st.size);
    zip_fclose(f);
    if (got < 0 || static_cast<zip_uint64_t>(got) != st.size)
        throw ParseError(std::string("truncated/corrupt DOCX entry: ") + name);
    return true;
}

void walk(const pugi::xml_node& node, std::string& out, bool inCell = false)
{
    for (pugi::xml_node child = node.first_child(); child; child = child.next_sibling())
    {
        const std::string name = child.name();
        if (name == "w:t")
        {
            out += child.text().get();
        }
        else if (name == "w:tab")
        {
            out += ' ';
        }
        else if (name == "w:br" || name == "w:cr")
        {
            out += '\n';
        }
        else if (name == "w:delText" || name == "w:instrText" || name == "w:fldChar")
        {
            // deleted revisions and field codes are not document text
        }
        else
        {
            walk(child, out, inCell || name == "w:tc");
            if (name == "w:p")
                out += inCell ? ' ' : '\n'; // cell paragraphs join with spaces
            else if (name == "w:tc")
                out += ' ';
            else if (name == "w:tr" || name == "w:tbl")
                out += '\n';
        }
    }
}
} // namespace

ParsedContent DocxParser::parse(const std::string& bytes, const std::string& fileName) const
{
    if (bytes.size() < 4 || bytes.compare(0, 2, "PK") != 0)
        throw ParseError("not a ZIP container (corrupt or not a real .docx): " + fileName);

    zip_error_t err;
    zip_error_init(&err);
    zip_source_t* src = zip_source_buffer_create(bytes.data(), bytes.size(), 0, &err);
    if (!src)
    {
        std::string msg = zip_error_strerror(&err);
        zip_error_fini(&err);
        throw ParseError("cannot read DOCX buffer: " + msg);
    }
    zip_t* raw = zip_open_from_source(src, ZIP_RDONLY | ZIP_CHECKCONS, &err);
    if (!raw)
    {
        zip_source_free(src);
        std::string msg = zip_error_strerror(&err);
        zip_error_fini(&err);
        throw ParseError("corrupt DOCX (zip): " + msg);
    }
    zip_error_fini(&err);
    std::unique_ptr<zip_t, ZipCloser> archive(raw);

    std::string documentXml;
    if (!readEntry(archive.get(), "word/document.xml", documentXml))
        throw ParseError("DOCX has no word/document.xml: " + fileName);

    pugi::xml_document doc;
    const pugi::xml_parse_result res = doc.load_buffer(documentXml.data(), documentXml.size());
    if (!res) throw ParseError(std::string("corrupt DOCX XML: ") + res.description());

    ParsedContent pc;
    std::string raw_text;
    walk(doc, raw_text);
    pc.text = text::normalizeWhitespace(raw_text);

    std::string coreXml;
    if (readEntry(archive.get(), "docProps/core.xml", coreXml))
    {
        pugi::xml_document core;
        if (core.load_buffer(coreXml.data(), coreXml.size()))
        {
            const pugi::xml_node props = core.first_child();
            pc.title = text::trim(props.child("dc:title").text().get());
            pc.author = text::trim(props.child("dc:creator").text().get());
        }
    }

    if (pc.text.empty()) throw ParseError("no extractable text");
    return pc;
}
