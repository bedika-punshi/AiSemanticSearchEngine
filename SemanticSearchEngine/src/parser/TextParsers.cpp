#include <algorithm>
#include <cctype>
#include <string_view>
#include <unordered_set>

#include "parser/ParserRegistry.h"
#include "parser/Parsers.h"
#include "util/Text.h"
#include "util/Utf8.h"

namespace
{
// Windows-1252 bytes 0x80..0x9F -> Unicode; other bytes map 1:1 (Latin-1).
std::string decodeLegacy(std::string_view s)
{
    static const char32_t cp1252[32] = {0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
                                        0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0xFFFD, 0x017D, 0xFFFD,
                                        0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
                                        0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178};
    std::string out;
    out.reserve(s.size() + s.size() / 4);
    for (unsigned char c : s)
    {
        if (c >= 0x80 && c <= 0x9F)
            utf8::append(out, cp1252[c - 0x80]);
        else
            utf8::append(out, c);
    }
    return out;
}

// Common decoding step for every text format: reject binary, strip BOM, fix encoding.
std::string decodeTextFile(const std::string& bytes, const std::string& fileName)
{
    if (bytes.empty()) throw ParseError("empty file");
    if (utf8::looksBinary(bytes)) throw ParseError("binary content (NUL bytes) in a text file: " + fileName);
    std::string_view view = utf8::stripBom(bytes);
    if (utf8::isValid(view)) return std::string(view);
    return decodeLegacy(view);
}

void requireText(const std::string& text)
{
    for (char c : text)
    {
        if (!std::isspace(static_cast<unsigned char>(c))) return;
    }
    throw ParseError("no extractable text");
}

bool isWordChar(unsigned char c) { return std::isalnum(c) || c >= 0x80; }

// ------------------------------------------------------------------ HTML helpers
const std::unordered_set<std::string>& blockTags()
{
    static const std::unordered_set<std::string> tags = {
        "p",          "div",        "br",      "li",       "ul",     "ol",      "h1",      "h2",     "h3",
        "h4",         "h5",         "h6",      "tr",       "table",  "section", "article", "header", "footer",
        "blockquote", "pre",        "hr",      "dt",       "dd",     "dl",      "nav",     "aside",  "main",
        "figure",     "figcaption", "form",    "address",  "body",   "html",    "caption", "thead",  "tbody",
        "tfoot",      "details",    "summary", "fieldset", "legend", "option",  "title"};
    return tags;
}

const std::unordered_set<std::string>& skippedTags()
{
    static const std::unordered_set<std::string> tags = {"script", "style", "noscript", "template", "svg"};
    return tags;
}

// Finds the end '>' of a tag starting at i (s[i] == '<'), honouring quoted attributes.
std::size_t findTagEnd(std::string_view s, std::size_t i)
{
    char quote = 0;
    for (std::size_t k = i + 1; k < s.size(); ++k)
    {
        const char c = s[k];
        if (quote)
        {
            if (c == quote) quote = 0;
        }
        else if (c == '"' || c == '\'')
        {
            quote = c;
        }
        else if (c == '>')
        {
            return k;
        }
    }
    return std::string_view::npos;
}

// Case-insensitive search for "</name" starting at pos.
std::size_t findClosingTag(std::string_view s, const std::string& name, std::size_t pos)
{
    const std::string needle = "</" + name;
    while (pos < s.size())
    {
        const std::size_t lt = s.find('<', pos);
        if (lt == std::string_view::npos) return lt;
        if (text::startsWithIgnoreCase(s.substr(lt), needle))
        {
            const std::size_t after = lt + needle.size();
            if (after >= s.size() || !std::isalnum(static_cast<unsigned char>(s[after]))) return lt;
        }
        pos = lt + 1;
    }
    return std::string_view::npos;
}

// Converts HTML/XML markup to plain text. Fills title if a <title> element exists.
std::string stripMarkup(std::string_view s, std::string* title)
{
    std::string out;
    out.reserve(s.size());
    std::size_t i = 0;
    while (i < s.size())
    {
        const char c = s[i];
        if (c != '<')
        {
            out.push_back(c);
            ++i;
            continue;
        }
        std::string_view rest = s.substr(i);
        if (rest.substr(0, 4) == "<!--")
        {
            const std::size_t end = s.find("-->", i + 4);
            i = (end == std::string_view::npos) ? s.size() : end + 3;
            continue;
        }
        if (rest.substr(0, 9) == "<![CDATA[")
        {
            const std::size_t end = s.find("]]>", i + 9);
            const std::size_t stop = (end == std::string_view::npos) ? s.size() : end;
            out.append(s.substr(i + 9, stop - i - 9));
            i = (end == std::string_view::npos) ? s.size() : end + 3;
            continue;
        }
        if (rest.size() < 2)
        {
            out.push_back(c);
            ++i;
            continue;
        }
        const char next = rest[1];
        const bool closing = next == '/';
        if (!(std::isalpha(static_cast<unsigned char>(next)) || closing || next == '!' || next == '?'))
        {
            out.push_back(c); // a literal '<' as in "a < b"
            ++i;
            continue;
        }
        const std::size_t end = findTagEnd(s, i);
        if (end == std::string_view::npos)
        {
            i = s.size(); // truncated tag at EOF
            continue;
        }
        if (next == '!' || next == '?')
        {
            i = end + 1; // doctype / processing instruction
            continue;
        }
        // Tag name
        std::size_t k = i + (closing ? 2 : 1);
        std::string name;
        while (k < end && (std::isalnum(static_cast<unsigned char>(s[k])) || s[k] == ':' || s[k] == '-'))
        {
            name.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(s[k]))));
            ++k;
        }
        const bool selfClosing = end > i && s[end - 1] == '/';
        i = end + 1;

        if (!closing && !selfClosing && skippedTags().count(name))
        {
            const std::size_t close = findClosingTag(s, name, i);
            if (close == std::string_view::npos)
            {
                i = s.size();
            }
            else
            {
                const std::size_t closeEnd = s.find('>', close);
                i = (closeEnd == std::string_view::npos) ? s.size() : closeEnd + 1;
            }
            continue;
        }
        if (!closing && name == "title" && title)
        {
            const std::size_t close = findClosingTag(s, name, i);
            const std::size_t stop = (close == std::string_view::npos) ? s.size() : close;
            if (title->empty())
                *title = text::trim(text::normalizeWhitespace(text::decodeEntities(s.substr(i, stop - i))));
            const std::size_t closeEnd = (close == std::string_view::npos) ? s.size() : s.find('>', close);
            i = (closeEnd == std::string_view::npos) ? s.size() : closeEnd + 1;
            out += "\n";
            continue;
        }
        if (name == "td" || name == "th")
        {
            out += " "; // keep table cells apart
        }
        else if (name == "br" || name == "li" || name == "tr" || name == "option" || name == "dt" || name == "dd")
        {
            if (!closing) out += "\n"; // line items: one break per item
        }
        else if (blockTags().count(name))
        {
            out += "\n\n";
        }
        // Inline tags (span, a, b, ...) emit nothing so "<b>bo</b>ld" stays "bold".
    }
    return text::normalizeWhitespace(text::decodeEntities(out));
}

// ------------------------------------------------------------------ Markdown helpers
std::string stripInlineMarkdown(const std::string& line)
{
    std::string out;
    out.reserve(line.size());
    std::size_t i = 0;
    const std::size_t n = line.size();
    while (i < n)
    {
        const char c = line[i];
        if (c == '\\' && i + 1 < n && std::ispunct(static_cast<unsigned char>(line[i + 1])))
        {
            out.push_back(line[i + 1]); // escaped literal
            i += 2;
            continue;
        }
        if (c == '`')
        {
            std::size_t ticks = 0;
            while (i + ticks < n && line[i + ticks] == '`') ++ticks;
            const std::string fence(ticks, '`');
            const std::size_t end = line.find(fence, i + ticks);
            if (end != std::string::npos)
            {
                out += text::trim(std::string_view(line).substr(i + ticks, end - i - ticks));
                i = end + ticks;
                continue;
            }
            out += fence;
            i += ticks;
            continue;
        }
        if (c == '!' && i + 1 < n && line[i + 1] == '[')
        {
            // image: keep alt text
            const std::size_t close = line.find(']', i + 2);
            if (close != std::string::npos && close + 1 < n && line[close + 1] == '(')
            {
                const std::size_t paren = line.find(')', close + 2);
                if (paren != std::string::npos)
                {
                    out += line.substr(i + 2, close - i - 2);
                    i = paren + 1;
                    continue;
                }
            }
        }
        if (c == '[')
        {
            const std::size_t close = line.find(']', i + 1);
            if (close != std::string::npos)
            {
                const std::string label = line.substr(i + 1, close - i - 1);
                if (close + 1 < n && line[close + 1] == '(')
                {
                    const std::size_t paren = line.find(')', close + 2);
                    if (paren != std::string::npos)
                    {
                        out += stripInlineMarkdown(label);
                        i = paren + 1;
                        continue;
                    }
                }
                if (close + 1 < n && line[close + 1] == '[')
                {
                    const std::size_t refEnd = line.find(']', close + 2);
                    if (refEnd != std::string::npos)
                    {
                        out += stripInlineMarkdown(label);
                        i = refEnd + 1;
                        continue;
                    }
                }
            }
        }
        if (c == '<')
        {
            // autolink <https://...> or inline HTML tag
            const std::size_t gt = line.find('>', i + 1);
            if (gt != std::string::npos)
            {
                const std::string inner = line.substr(i + 1, gt - i - 1);
                if (inner.find("://") != std::string::npos || inner.find('@') != std::string::npos)
                {
                    out += inner;
                    i = gt + 1;
                    continue;
                }
                if (!inner.empty() && (std::isalpha(static_cast<unsigned char>(inner[0])) || inner[0] == '/'))
                {
                    i = gt + 1; // drop inline HTML tag
                    continue;
                }
            }
        }
        if (c == '*' || c == '~')
        {
            // emphasis / strikethrough markers
            while (i < n && line[i] == c) ++i;
            continue;
        }
        if (c == '_')
        {
            // Only treat '_' as emphasis at word boundaries (keep snake_case intact).
            std::size_t run = 0;
            while (i + run < n && line[i + run] == '_') ++run;
            const bool leftWord = i > 0 && isWordChar(static_cast<unsigned char>(line[i - 1]));
            const bool rightWord = i + run < n && isWordChar(static_cast<unsigned char>(line[i + run]));
            if (leftWord && rightWord)
            {
                out.append(run, '_');
            }
            i += run;
            continue;
        }
        out.push_back(c);
        ++i;
    }
    return out;
}

bool isHorizontalRule(const std::string& t)
{
    if (t.size() < 3) return false;
    const char c = t[0];
    if (c != '-' && c != '*' && c != '_') return false;
    int count = 0;
    for (char ch : t)
    {
        if (ch == c)
            ++count;
        else if (ch != ' ')
            return false;
    }
    return count >= 3;
}

bool isTableSeparator(const std::string& t)
{
    if (t.find('-') == std::string::npos) return false;
    for (char ch : t)
    {
        if (ch != '|' && ch != '-' && ch != ':' && ch != ' ') return false;
    }
    return t.find('|') != std::string::npos || t.find(':') != std::string::npos;
}

// Removes list / quote / heading markers at the start of a trimmed line.
std::string stripBlockMarkers(std::string t, int* headingLevel)
{
    *headingLevel = 0;
    // blockquotes (possibly nested)
    while (!t.empty() && t[0] == '>')
    {
        t = text::trim(t.substr(1));
    }
    // ATX headings
    if (!t.empty() && t[0] == '#')
    {
        std::size_t h = 0;
        while (h < t.size() && t[h] == '#') ++h;
        if (h <= 6 && (h == t.size() || t[h] == ' '))
        {
            *headingLevel = static_cast<int>(h);
            t = text::trim(t.substr(h));
            while (!t.empty() && t.back() == '#') t.pop_back(); // closing hashes
            return text::trim(t);
        }
    }
    // unordered list
    if (t.size() >= 2 && (t[0] == '-' || t[0] == '*' || t[0] == '+') && t[1] == ' ')
    {
        t = text::trim(t.substr(2));
    }
    else
    {
        // ordered list "1." or "1)"
        std::size_t d = 0;
        while (d < t.size() && std::isdigit(static_cast<unsigned char>(t[d]))) ++d;
        if (d > 0 && d < 10 && d + 1 < t.size() && (t[d] == '.' || t[d] == ')') && t[d + 1] == ' ')
            t = text::trim(t.substr(d + 2));
    }
    // task list
    if (t.rfind("[ ] ", 0) == 0 || t.rfind("[x] ", 0) == 0 || t.rfind("[X] ", 0) == 0) t = t.substr(4);
    return t;
}
} // namespace

// ====================================================================== PlainText
ParsedContent PlainTextParser::parse(const std::string& bytes, const std::string& fileName) const
{
    ParsedContent pc;
    pc.text = text::normalizeWhitespace(decodeTextFile(bytes, fileName));
    requireText(pc.text);
    return pc;
}

// ====================================================================== Markdown
ParsedContent MarkdownParser::parse(const std::string& bytes, const std::string& fileName) const
{
    const std::string src = decodeTextFile(bytes, fileName);
    std::vector<std::string> lines = text::split(src, '\n');
    for (auto& l : lines)
    {
        if (!l.empty() && l.back() == '\r') l.pop_back();
    }

    ParsedContent pc;
    std::string out;
    std::size_t i = 0;

    // YAML front matter
    if (!lines.empty() && text::trim(lines[0]) == "---")
    {
        for (std::size_t k = 1; k < lines.size(); ++k)
        {
            const std::string t = text::trim(lines[k]);
            if (t == "---" || t == "...")
            {
                for (std::size_t m = 1; m < k; ++m)
                {
                    const auto colon = lines[m].find(':');
                    if (colon == std::string::npos) continue;
                    const std::string key = text::toLower(text::trim(lines[m].substr(0, colon)));
                    std::string val = text::trim(lines[m].substr(colon + 1));
                    if (val.size() >= 2 && (val.front() == '"' || val.front() == '\'') && val.back() == val.front())
                        val = val.substr(1, val.size() - 2);
                    if (key == "title")
                        pc.title = val;
                    else if (key == "author")
                        pc.author = val;
                }
                i = k + 1;
                break;
            }
        }
    }

    bool inFence = false;
    std::string fenceMarker;
    bool inHtmlComment = false;
    for (; i < lines.size(); ++i)
    {
        const std::string& raw = lines[i];
        const std::string t = text::trim(raw);

        if (inHtmlComment)
        {
            if (t.find("-->") != std::string::npos) inHtmlComment = false;
            continue;
        }
        if (inFence)
        {
            if (t.rfind(fenceMarker, 0) == 0 && text::trim(t.substr(fenceMarker.size())).empty())
            {
                inFence = false;
                out += "\n";
            }
            else
            {
                out += raw + "\n"; // code is kept verbatim
            }
            continue;
        }
        if (t.rfind("```", 0) == 0 || t.rfind("~~~", 0) == 0)
        {
            inFence = true;
            fenceMarker = t.substr(0, 3);
            out += "\n";
            continue;
        }
        if (t.rfind("<!--", 0) == 0)
        {
            if (t.find("-->") == std::string::npos) inHtmlComment = true;
            continue;
        }
        if (t.empty())
        {
            out += "\n";
            continue;
        }
        // Setext heading underline: previous line is the heading text.
        if (i > 0 && !text::trim(lines[i - 1]).empty() &&
            (t.find_first_not_of('=') == std::string::npos || t.find_first_not_of('-') == std::string::npos))
        {
            if (t[0] == '=' && pc.title.empty()) pc.title = stripInlineMarkdown(text::trim(lines[i - 1]));
            out += "\n";
            continue;
        }
        if (isTableSeparator(t)) continue; // |---|---| keeps the table rows together
        if (isHorizontalRule(t))
        {
            out += "\n";
            continue;
        }
        // reference definition: [id]: url
        if (t[0] == '[')
        {
            const auto close = t.find("]:");
            if (close != std::string::npos && t.find(' ', 0) > close) continue;
        }
        int level = 0;
        std::string body = stripBlockMarkers(t, &level);
        // table row: | a | b |
        if (body.find('|') != std::string::npos && (body.front() == '|' || body.back() == '|'))
        {
            std::string row;
            for (auto& cell : text::split(body, '|'))
            {
                const std::string c = text::trim(cell);
                if (c.empty()) continue;
                if (!row.empty()) row += "; ";
                row += c;
            }
            body = row;
        }
        body = text::decodeEntities(stripInlineMarkdown(body));
        if (level == 1 && pc.title.empty()) pc.title = text::trim(body);
        if (level > 0)
        {
            out += "\n" + body + "\n\n"; // headings are their own paragraph
        }
        else
        {
            out += body + "\n";
        }
    }

    pc.text = text::normalizeWhitespace(out);
    requireText(pc.text);
    return pc;
}

// ====================================================================== CSV
ParsedContent CsvParser::parse(const std::string& bytes, const std::string& fileName) const
{
    const std::string src = decodeTextFile(bytes, fileName);

    // Delimiter detection on the first line (outside quotes).
    char delim = ',';
    if (ParserRegistry::extensionOf(fileName) == ".tsv")
    {
        delim = '\t';
    }
    else
    {
        int counts[3] = {0, 0, 0};
        const char cands[3] = {',', ';', '\t'};
        bool q = false;
        for (char c : src)
        {
            if (c == '"') q = !q;
            if (!q && c == '\n') break;
            if (!q)
                for (int k = 0; k < 3; ++k)
                    if (c == cands[k]) ++counts[k];
        }
        int best = 0;
        for (int k = 1; k < 3; ++k)
            if (counts[k] > counts[best]) best = k;
        delim = cands[best];
    }

    // RFC 4180 record parser.
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> row;
    std::string field;
    bool inQuotes = false;
    bool fieldStarted = false;
    for (std::size_t i = 0; i < src.size(); ++i)
    {
        const char c = src[i];
        if (inQuotes)
        {
            if (c == '"')
            {
                if (i + 1 < src.size() && src[i + 1] == '"')
                {
                    field.push_back('"');
                    ++i;
                }
                else
                {
                    inQuotes = false;
                }
            }
            else
            {
                field.push_back(c);
            }
            continue;
        }
        if (c == '"' && !fieldStarted)
        {
            inQuotes = true;
            fieldStarted = true;
        }
        else if (c == delim)
        {
            row.push_back(text::trim(field));
            field.clear();
            fieldStarted = false;
        }
        else if (c == '\n' || c == '\r')
        {
            if (c == '\r' && i + 1 < src.size() && src[i + 1] == '\n') ++i;
            row.push_back(text::trim(field));
            field.clear();
            fieldStarted = false;
            rows.push_back(std::move(row));
            row.clear();
        }
        else
        {
            field.push_back(c);
            fieldStarted = true;
        }
    }
    // Lenient on an unterminated quote at EOF: keep what we have.
    if (fieldStarted || !field.empty() || !row.empty())
    {
        row.push_back(text::trim(field));
        rows.push_back(std::move(row));
    }
    rows.erase(
        std::remove_if(rows.begin(), rows.end(), [](const std::vector<std::string>& r)
                       { return std::all_of(r.begin(), r.end(), [](const std::string& f) { return f.empty(); }); }),
        rows.end());
    if (rows.empty()) throw ParseError("CSV contains no rows");

    // Header heuristic: first row non-empty, non-numeric cells, and more rows follow.
    auto isNumeric = [](const std::string& f)
    {
        if (f.empty()) return false;
        bool digit = false;
        for (char c : f)
        {
            if (std::isdigit(static_cast<unsigned char>(c)))
                digit = true;
            else if (c != '.' && c != '-' && c != '+' && c != ',' && c != 'e' && c != 'E')
                return false;
        }
        return digit;
    };
    const bool hasHeader = rows.size() > 1 && std::all_of(rows[0].begin(), rows[0].end(), [&](const std::string& f)
                                                          { return !f.empty() && !isNumeric(f); });

    std::string out;
    std::vector<std::string> header;
    std::size_t first = 0;
    if (hasHeader)
    {
        header = rows[0];
        first = 1;
        out += "Columns: ";
        for (std::size_t k = 0; k < header.size(); ++k) out += (k ? ", " : "") + header[k];
        out += ".\n\n";
    }
    for (std::size_t r = first; r < rows.size(); ++r)
    {
        std::string line;
        for (std::size_t k = 0; k < rows[r].size(); ++k)
        {
            const std::string& v = rows[r][k];
            if (v.empty()) continue;
            if (!line.empty()) line += "; ";
            if (hasHeader && k < header.size())
                line += header[k] + ": " + v;
            else
                line += v;
        }
        if (!line.empty()) out += line + ".\n";
    }
    ParsedContent pc;
    pc.text = text::normalizeWhitespace(out);
    requireText(pc.text);
    return pc;
}

// ====================================================================== HTML
ParsedContent HtmlParser::parse(const std::string& bytes, const std::string& fileName) const
{
    const std::string src = decodeTextFile(bytes, fileName);
    ParsedContent pc;
    pc.text = stripMarkup(src, &pc.title);
    requireText(pc.text);
    return pc;
}

// ====================================================================== Source code
std::vector<std::string> SourceCodeParser::extensions() const
{
    return {".c",  ".cc",  ".cpp", ".cxx", ".h",   ".hh", ".hpp", ".hxx", ".py", ".java",
            ".js", ".jsx", ".mjs", ".ts",  ".tsx", ".go", ".rs",  ".cs",  ".rb", ".sh"};
}

std::string SourceCodeParser::languageFor(const std::string& ext)
{
    if (ext == ".c") return "C";
    if (ext == ".h") return "C/C++ header";
    if (ext == ".cc" || ext == ".cpp" || ext == ".cxx" || ext == ".hh" || ext == ".hpp" || ext == ".hxx") return "C++";
    if (ext == ".py") return "Python";
    if (ext == ".java") return "Java";
    if (ext == ".js" || ext == ".jsx" || ext == ".mjs") return "JavaScript";
    if (ext == ".ts" || ext == ".tsx") return "TypeScript";
    if (ext == ".go") return "Go";
    if (ext == ".rs") return "Rust";
    if (ext == ".cs") return "C#";
    if (ext == ".rb") return "Ruby";
    if (ext == ".sh") return "Shell";
    return "Source";
}

ParsedContent SourceCodeParser::parse(const std::string& bytes, const std::string& fileName) const
{
    const std::string src = decodeTextFile(bytes, fileName);
    // Keep indentation-insensitive text: normalizeWhitespace trims lines, which is fine for
    // retrieval; blank-line structure (function boundaries) is preserved as paragraphs.
    std::string body = text::normalizeWhitespace(src);
    requireText(body);
    ParsedContent pc;
    const std::string base = fileName.substr(fileName.find_last_of("/\\") + 1);
    pc.text = "File: " + base + " (" + languageFor(ParserRegistry::extensionOf(fileName)) + " source)\n\n" + body;
    return pc;
}
