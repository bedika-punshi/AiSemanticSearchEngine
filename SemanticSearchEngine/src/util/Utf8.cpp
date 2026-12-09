#include "util/Utf8.h"

namespace utf8
{
namespace
{
constexpr char32_t kReplacement = 0xFFFD;

// Decodes one code point starting at s[i]; advances i. Returns kReplacement on error.
char32_t decodeOne(std::string_view s, std::size_t& i)
{
    const unsigned char c0 = static_cast<unsigned char>(s[i]);
    if (c0 < 0x80)
    {
        ++i;
        return c0;
    }
    int len = 0;
    char32_t cp = 0;
    char32_t min = 0;
    if ((c0 & 0xE0) == 0xC0)
    {
        len = 2;
        cp = c0 & 0x1F;
        min = 0x80;
    }
    else if ((c0 & 0xF0) == 0xE0)
    {
        len = 3;
        cp = c0 & 0x0F;
        min = 0x800;
    }
    else if ((c0 & 0xF8) == 0xF0)
    {
        len = 4;
        cp = c0 & 0x07;
        min = 0x10000;
    }
    else
    {
        ++i;
        return kReplacement;
    }
    if (i + len > s.size())
    {
        ++i;
        return kReplacement;
    }
    for (int k = 1; k < len; ++k)
    {
        const unsigned char ck = static_cast<unsigned char>(s[i + k]);
        if ((ck & 0xC0) != 0x80)
        {
            ++i; // resync on the next byte
            return kReplacement;
        }
        cp = (cp << 6) | (ck & 0x3F);
    }
    i += len;
    if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return kReplacement;
    return cp;
}
} // namespace

void append(std::string& out, char32_t cp)
{
    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = kReplacement;
    if (cp < 0x80)
    {
        out.push_back(static_cast<char>(cp));
    }
    else if (cp < 0x800)
    {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
    else if (cp < 0x10000)
    {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
    else
    {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

std::vector<char32_t> decode(std::string_view s)
{
    std::vector<char32_t> out;
    out.reserve(s.size());
    std::size_t i = 0;
    while (i < s.size()) out.push_back(decodeOne(s, i));
    return out;
}

std::string encode(const std::vector<char32_t>& cps)
{
    std::string out;
    out.reserve(cps.size());
    for (char32_t cp : cps) append(out, cp);
    return out;
}

std::string sanitize(std::string_view s)
{
    if (isValid(s)) return std::string(s);
    std::string out;
    out.reserve(s.size());
    std::size_t i = 0;
    while (i < s.size()) append(out, decodeOne(s, i));
    return out;
}

bool isValid(std::string_view s)
{
    std::size_t i = 0;
    while (i < s.size())
    {
        const std::size_t before = i;
        const char32_t cp = decodeOne(s, i);
        if (cp == kReplacement)
        {
            // A literal U+FFFD (EF BF BD) is valid input.
            if (!(i - before == 3 && static_cast<unsigned char>(s[before]) == 0xEF)) return false;
        }
    }
    return true;
}

std::string fromUtf16le(const unsigned short* data, std::size_t units)
{
    std::string out;
    out.reserve(units);
    for (std::size_t i = 0; i < units; ++i)
    {
        char32_t u = data[i];
        if (u == 0) break;
        if (u >= 0xD800 && u <= 0xDBFF && i + 1 < units && data[i + 1] >= 0xDC00 && data[i + 1] <= 0xDFFF)
        {
            u = 0x10000 + ((u - 0xD800) << 10) + (data[i + 1] - 0xDC00);
            ++i;
        }
        append(out, u);
    }
    return out;
}

bool looksBinary(std::string_view s)
{
    const std::size_t n = std::min<std::size_t>(s.size(), 8192);
    for (std::size_t i = 0; i < n; ++i)
    {
        if (s[i] == '\0') return true;
    }
    return false;
}

std::string_view stripBom(std::string_view s)
{
    if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF && static_cast<unsigned char>(s[1]) == 0xBB &&
        static_cast<unsigned char>(s[2]) == 0xBF)
    {
        s.remove_prefix(3);
    }
    return s;
}

std::string truncate(const std::string& s, std::size_t maxBytes)
{
    if (s.size() <= maxBytes) return s;
    std::size_t cut = maxBytes;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
    return s.substr(0, cut);
}
} // namespace utf8
