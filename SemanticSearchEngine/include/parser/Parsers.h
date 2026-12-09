#pragma once

#include "parser/IParser.h"

// .txt (and other plain-text formats). Rejects binary data; decodes invalid
// UTF-8 as Windows-1252/Latin-1.
class PlainTextParser : public IParser
{
public:
    std::string name() const override { return "text"; }
    std::vector<std::string> extensions() const override { return {".txt", ".text", ".log", ".json"}; }
    ParsedContent parse(const std::string& bytes, const std::string& fileName) const override;
};

// .md: strips front matter, headings, emphasis, links/images, code fences,
// list/quote markers, tables and inline HTML. Title = first H1 (or front matter).
class MarkdownParser : public IParser
{
public:
    std::string name() const override { return "markdown"; }
    std::vector<std::string> extensions() const override { return {".md", ".markdown"}; }
    ParsedContent parse(const std::string& bytes, const std::string& fileName) const override;
};

// .csv/.tsv: RFC 4180 (quoted fields, escaped quotes, embedded newlines),
// delimiter auto-detection; each row becomes "header: value; header: value."
class CsvParser : public IParser
{
public:
    std::string name() const override { return "csv"; }
    std::vector<std::string> extensions() const override { return {".csv", ".tsv"}; }
    ParsedContent parse(const std::string& bytes, const std::string& fileName) const override;
};

// .html/.htm/.xml: removes tags, comments, <script>/<style>/<noscript>/<template>,
// decodes entities, keeps block structure as line breaks. Title = <title>.
class HtmlParser : public IParser
{
public:
    std::string name() const override { return "html"; }
    std::vector<std::string> extensions() const override { return {".html", ".htm", ".xhtml", ".xml"}; }
    ParsedContent parse(const std::string& bytes, const std::string& fileName) const override;
};

// Source files: keeps code and comments verbatim (identifiers carry meaning),
// prefixes a "File: name (Language source)" line.
class SourceCodeParser : public IParser
{
public:
    std::string name() const override { return "source"; }
    std::vector<std::string> extensions() const override;
    ParsedContent parse(const std::string& bytes, const std::string& fileName) const override;
    static std::string languageFor(const std::string& extension);
};

// .docx via libzip + pugixml. Reads word/document.xml and docProps/core.xml.
class DocxParser : public IParser
{
public:
    std::string name() const override { return "docx"; }
    std::vector<std::string> extensions() const override { return {".docx"}; }
    ParsedContent parse(const std::string& bytes, const std::string& fileName) const override;
};

#ifdef SSE_HAVE_PDFIUM
// .pdf via PDFium. PDFium is not thread-safe, so calls are serialised internally.
class PdfParser : public IParser
{
public:
    std::string name() const override { return "pdf"; }
    std::vector<std::string> extensions() const override { return {".pdf"}; }
    ParsedContent parse(const std::string& bytes, const std::string& fileName) const override;
};
#endif
