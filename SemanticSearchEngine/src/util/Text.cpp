#include "util/Text.h"

#include <cctype>
#include <unordered_map>

#include "util/Utf8.h"

namespace text
{
namespace
{
const std::unordered_map<std::string, char32_t>& namedEntities()
{
    static const std::unordered_map<std::string, char32_t> table = {
        {"amp", '&'},       {"lt", '<'},        {"gt", '>'},        {"quot", '"'},      {"apos", '\''},
        {"nbsp", 0xA0},     {"ensp", 0x2002},   {"emsp", 0x2003},   {"thinsp", 0x2009}, {"zwnj", 0x200C},
        {"zwj", 0x200D},    {"shy", 0xAD},      {"copy", 0xA9},     {"reg", 0xAE},      {"trade", 0x2122},
        {"mdash", 0x2014},  {"ndash", 0x2013},  {"hellip", 0x2026}, {"lsquo", 0x2018},  {"rsquo", 0x2019},
        {"sbquo", 0x201A},  {"ldquo", 0x201C},  {"rdquo", 0x201D},  {"bdquo", 0x201E},  {"laquo", 0xAB},
        {"raquo", 0xBB},    {"lsaquo", 0x2039}, {"rsaquo", 0x203A}, {"bull", 0x2022},   {"middot", 0xB7},
        {"para", 0xB6},     {"sect", 0xA7},     {"deg", 0xB0},      {"plusmn", 0xB1},   {"times", 0xD7},
        {"divide", 0xF7},   {"micro", 0xB5},    {"cent", 0xA2},     {"pound", 0xA3},    {"euro", 0x20AC},
        {"yen", 0xA5},      {"curren", 0xA4},   {"iexcl", 0xA1},    {"iquest", 0xBF},   {"frac12", 0xBD},
        {"frac14", 0xBC},   {"frac34", 0xBE},   {"sup1", 0xB9},     {"sup2", 0xB2},     {"sup3", 0xB3},
        {"acute", 0xB4},    {"uml", 0xA8},      {"cedil", 0xB8},    {"macr", 0xAF},     {"ordf", 0xAA},
        {"ordm", 0xBA},     {"not", 0xAC},      {"brvbar", 0xA6},   {"larr", 0x2190},   {"rarr", 0x2192},
        {"uarr", 0x2191},   {"darr", 0x2193},   {"harr", 0x2194},   {"rArr", 0x21D2},   {"lArr", 0x21D0},
        {"hArr", 0x21D4},   {"le", 0x2264},     {"ge", 0x2265},     {"ne", 0x2260},     {"asymp", 0x2248},
        {"infin", 0x221E},  {"minus", 0x2212},  {"sum", 0x2211},    {"prod", 0x220F},   {"radic", 0x221A},
        {"part", 0x2202},   {"forall", 0x2200}, {"exist", 0x2203},  {"isin", 0x2208},   {"empty", 0x2205},
        {"alpha", 0x3B1},   {"beta", 0x3B2},    {"gamma", 0x3B3},   {"delta", 0x3B4},   {"epsilon", 0x3B5},
        {"lambda", 0x3BB},  {"mu", 0x3BC},      {"pi", 0x3C0},      {"sigma", 0x3C3},   {"omega", 0x3C9},
        {"Agrave", 0xC0},   {"Aacute", 0xC1},   {"Acirc", 0xC2},    {"Atilde", 0xC3},   {"Auml", 0xC4},
        {"Aring", 0xC5},    {"AElig", 0xC6},    {"Ccedil", 0xC7},   {"Egrave", 0xC8},   {"Eacute", 0xC9},
        {"Ecirc", 0xCA},    {"Euml", 0xCB},     {"Igrave", 0xCC},   {"Iacute", 0xCD},   {"Icirc", 0xCE},
        {"Iuml", 0xCF},     {"ETH", 0xD0},      {"Ntilde", 0xD1},   {"Ograve", 0xD2},   {"Oacute", 0xD3},
        {"Ocirc", 0xD4},    {"Otilde", 0xD5},   {"Ouml", 0xD6},     {"Oslash", 0xD8},   {"Ugrave", 0xD9},
        {"Uacute", 0xDA},   {"Ucirc", 0xDB},    {"Uuml", 0xDC},     {"Yacute", 0xDD},   {"THORN", 0xDE},
        {"szlig", 0xDF},    {"agrave", 0xE0},   {"aacute", 0xE1},   {"acirc", 0xE2},    {"atilde", 0xE3},
        {"auml", 0xE4},     {"aring", 0xE5},    {"aelig", 0xE6},    {"ccedil", 0xE7},   {"egrave", 0xE8},
        {"eacute", 0xE9},   {"ecirc", 0xEA},    {"euml", 0xEB},     {"igrave", 0xEC},   {"iacute", 0xED},
        {"icirc", 0xEE},    {"iuml", 0xEF},     {"eth", 0xF0},      {"ntilde", 0xF1},   {"ograve", 0xF2},
        {"oacute", 0xF3},   {"ocirc", 0xF4},    {"otilde", 0xF5},   {"ouml", 0xF6},     {"oslash", 0xF8},
        {"ugrave", 0xF9},   {"uacute", 0xFA},   {"ucirc", 0xFB},    {"uuml", 0xFC},     {"yacute", 0xFD},
        {"thorn", 0xFE},    {"yuml", 0xFF},     {"OElig", 0x152},   {"oelig", 0x153},   {"Scaron", 0x160},
        {"scaron", 0x161},  {"Yuml", 0x178},    {"fnof", 0x192},    {"circ", 0x2C6},    {"tilde", 0x2DC},
        {"dagger", 0x2020}, {"Dagger", 0x2021}, {"permil", 0x2030}, {"prime", 0x2032},  {"Prime", 0x2033},
        {"oline", 0x203E},  {"frasl", 0x2044},  {"spades", 0x2660}, {"clubs", 0x2663},  {"hearts", 0x2665},
        {"diams", 0x2666},  {"check", 0x2713},  {"star", 0x2606},   {"Tab", '\t'},      {"NewLine", '\n'},
    };
    return table;
}

bool isHspace(unsigned char c) { return c == ' ' || c == '\t' || c == '\f' || c == '\v'; }
} // namespace

std::string decodeEntities(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    std::size_t i = 0;
    while (i < s.size())
    {
        if (s[i] != '&')
        {
            out.push_back(s[i++]);
            continue;
        }
        const std::size_t semi = s.find(';', i + 1);
        if (semi == std::string_view::npos || semi - i > 32)
        {
            out.push_back(s[i++]);
            continue;
        }
        std::string_view body = s.substr(i + 1, semi - i - 1);
        bool decoded = false;
        if (!body.empty() && body[0] == '#')
        {
            char32_t cp = 0;
            bool ok = body.size() > 1;
            const bool hex = body.size() > 1 && (body[1] == 'x' || body[1] == 'X');
            for (std::size_t k = hex ? 2 : 1; ok && k < body.size(); ++k)
            {
                const char c = body[k];
                int digit;
                if (c >= '0' && c <= '9')
                    digit = c - '0';
                else if (hex && c >= 'a' && c <= 'f')
                    digit = c - 'a' + 10;
                else if (hex && c >= 'A' && c <= 'F')
                    digit = c - 'A' + 10;
                else
                {
                    ok = false;
                    break;
                }
                cp = cp * (hex ? 16 : 10) + digit;
                if (cp > 0x10FFFF) ok = false;
            }
            if (ok && (!hex || body.size() > 2))
            {
                if (cp == 0) cp = 0xFFFD;
                utf8::append(out, cp);
                decoded = true;
            }
        }
        else
        {
            const auto& table = namedEntities();
            auto it = table.find(std::string(body));
            if (it != table.end())
            {
                utf8::append(out, it->second);
                decoded = true;
            }
        }
        if (decoded)
        {
            i = semi + 1;
        }
        else
        {
            out.push_back(s[i++]);
        }
    }
    return out;
}

std::string normalizeWhitespace(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    std::string line;
    int blankRun = 0;
    bool any = false;

    auto flushLine = [&]()
    {
        // trim
        std::size_t b = 0, e = line.size();
        while (b < e && line[b] == ' ') ++b;
        while (e > b && line[e - 1] == ' ') --e;
        if (b == e)
        {
            ++blankRun;
        }
        else
        {
            if (any) out += (blankRun > 0) ? "\n\n" : "\n";
            out.append(line, b, e - b);
            any = true;
            blankRun = 0;
        }
        line.clear();
    };

    for (std::size_t i = 0; i < s.size(); ++i)
    {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c == '\r')
        {
            if (i + 1 < s.size() && s[i + 1] == '\n') ++i;
            flushLine();
            continue;
        }
        if (c == '\n')
        {
            flushLine();
            continue;
        }
        // U+00A0 NBSP (C2 A0) -> space
        if (c == 0xC2 && i + 1 < s.size() && static_cast<unsigned char>(s[i + 1]) == 0xA0)
        {
            ++i;
            c = ' ';
        }
        if (isHspace(c))
        {
            if (!line.empty() && line.back() != ' ') line.push_back(' ');
            continue;
        }
        if (c < 0x20) continue; // drop other control characters
        line.push_back(static_cast<char>(c));
    }
    flushLine();
    return out;
}

std::string toLower(std::string_view s)
{
    std::string out(s);
    for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string trim(std::string_view s)
{
    std::size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return std::string(s.substr(b, e - b));
}

bool startsWithIgnoreCase(std::string_view s, std::string_view prefix)
{
    if (s.size() < prefix.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i)
    {
        if (std::tolower(static_cast<unsigned char>(s[i])) != std::tolower(static_cast<unsigned char>(prefix[i])))
            return false;
    }
    return true;
}

std::vector<std::string> split(std::string_view s, char sep)
{
    std::vector<std::string> out;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= s.size(); ++i)
    {
        if (i == s.size() || s[i] == sep)
        {
            out.emplace_back(s.substr(start, i - start));
            start = i + 1;
        }
    }
    return out;
}
} // namespace text
