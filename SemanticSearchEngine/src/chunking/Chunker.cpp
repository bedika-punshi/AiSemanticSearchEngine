#include "chunking/Chunker.h"

#include <cctype>
#include <stdexcept>

#include "util/Text.h"
#include "util/Utf8.h"

namespace
{
bool isClosingPunct(unsigned char c) { return c == '"' || c == '\'' || c == ')' || c == ']'; }

// U+3002 。  U+FF01 ！  U+FF1F ？ (always sentence-final in CJK text)
bool cjkTerminatorAt(const std::string& s, std::size_t i, std::size_t* len)
{
    if (i + 3 > s.size()) return false;
    const unsigned char a = s[i], b = s[i + 1], c = s[i + 2];
    const bool hit = (a == 0xE3 && b == 0x80 && c == 0x82) || (a == 0xEF && b == 0xBC && (c == 0x81 || c == 0x9F));
    if (hit) *len = 3;
    return hit;
}

std::vector<std::string> splitWords(const std::string& s)
{
    std::vector<std::string> words;
    std::string cur;
    for (char c : s)
    {
        if (c == ' ' || c == '\n' || c == '\t')
        {
            if (!cur.empty()) words.push_back(std::move(cur));
            cur.clear();
        }
        else
        {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) words.push_back(std::move(cur));
    return words;
}
} // namespace

Chunker::Chunker(const Tokenizer& tokenizer, int chunkTokens, int overlapTokens)
    : tokenizer_(tokenizer), chunkTokens_(chunkTokens), overlapTokens_(overlapTokens)
{
    if (chunkTokens_ < 8) throw std::invalid_argument("chunkTokens must be >= 8");
    if (overlapTokens_ < 0 || overlapTokens_ >= chunkTokens_)
        throw std::invalid_argument("overlapTokens must be in [0, chunkTokens)");
}

std::vector<std::string> Chunker::splitSentences(const std::string& paragraph)
{
    std::vector<std::string> out;
    std::size_t start = 0;
    const std::size_t n = paragraph.size();
    auto emit = [&](std::size_t end)
    {
        std::string s = text::trim(std::string_view(paragraph).substr(start, end - start));
        if (!s.empty()) out.push_back(std::move(s));
        start = end;
    };
    for (std::size_t i = 0; i < n; ++i)
    {
        const unsigned char c = paragraph[i];
        if (c == '\n')
        {
            emit(i); // line breaks (lists, table rows, CSV rows) are boundaries
            start = i + 1;
            continue;
        }
        std::size_t cjkLen = 0;
        if (cjkTerminatorAt(paragraph, i, &cjkLen))
        {
            emit(i + cjkLen);
            i += cjkLen - 1;
            continue;
        }
        if (c == '.' || c == '!' || c == '?')
        {
            std::size_t j = i + 1;
            while (j < n && (paragraph[j] == '.' || paragraph[j] == '!' || paragraph[j] == '?')) ++j;
            while (j < n && isClosingPunct(static_cast<unsigned char>(paragraph[j]))) ++j;
            if (j >= n)
            {
                emit(n);
                i = n;
                break;
            }
            if (paragraph[j] != ' ') continue; // "3.14", "e.g.foo", "a.b"
            std::size_t k = j;
            while (k < n && paragraph[k] == ' ') ++k;
            if (k >= n)
            {
                emit(n);
                break;
            }
            const unsigned char next = paragraph[k];
            // A lower-case continuation ("e.g. this") is not a new sentence.
            const bool newSentence = std::isupper(next) || std::isdigit(next) || next == '"' || next == '\'' ||
                                     next == '(' || next == '[' || next >= 0x80;
            if (newSentence)
            {
                emit(j);
                i = j - 1;
            }
        }
    }
    if (start < n) emit(n);
    return out;
}

std::vector<Chunker::Segment> Chunker::segment(const std::string& text) const
{
    std::vector<Segment> segs;
    std::size_t pos = 0;
    while (pos <= text.size())
    {
        std::size_t brk = text.find("\n\n", pos);
        const std::size_t end = (brk == std::string::npos) ? text.size() : brk;
        const std::string para = text.substr(pos, end - pos);
        bool first = true;
        for (auto& sentence : splitSentences(para))
        {
            Segment s;
            s.tokens = static_cast<int>(tokenizer_.countTokens(sentence));
            s.text = std::move(sentence);
            s.paragraphStart = first;
            first = false;
            if (s.tokens == 0) continue; // e.g. only control characters
            segs.push_back(std::move(s));
        }
        if (brk == std::string::npos) break;
        pos = brk + 2;
    }
    return segs;
}

void Chunker::splitLongSegment(const Segment& seg, int budget, std::vector<Segment>& out) const
{
    // Word-level packing. Tokenisation splits on whitespace, so token counts of
    // words add up exactly to the count of the joined text.
    Segment cur;
    cur.paragraphStart = seg.paragraphStart;
    for (const auto& word : splitWords(seg.text))
    {
        int wt = static_cast<int>(tokenizer_.countTokens(word));
        if (wt > budget)
        {
            // Pathological "word" (e.g. 300 punctuation marks): split by code points.
            const auto cps = utf8::decode(word);
            std::size_t step = static_cast<std::size_t>(budget);
            for (std::size_t i = 0; i < cps.size();)
            {
                std::size_t len = std::min(step, cps.size() - i);
                std::string piece;
                int pt = 0;
                for (;;)
                {
                    piece = utf8::encode(std::vector<char32_t>(cps.begin() + i, cps.begin() + i + len));
                    pt = static_cast<int>(tokenizer_.countTokens(piece));
                    if (pt <= budget || len == 1) break;
                    len = std::max<std::size_t>(1, len / 2);
                }
                if (!cur.text.empty())
                {
                    out.push_back(std::move(cur));
                    cur = Segment{};
                }
                out.push_back(Segment{piece, pt, false});
                i += len;
            }
            continue;
        }
        if (cur.tokens + wt > budget && !cur.text.empty())
        {
            out.push_back(std::move(cur));
            cur = Segment{};
        }
        if (!cur.text.empty()) cur.text += ' ';
        cur.text += word;
        cur.tokens += wt;
    }
    if (!cur.text.empty()) out.push_back(std::move(cur));
}

std::vector<Chunker::Segment> Chunker::wordTail(const std::vector<Segment>& chunk, int budget) const
{
    // Trailing words of the chunk whose tokens fit in budget.
    std::vector<std::string> words;
    for (const auto& s : chunk)
        for (auto& w : splitWords(s.text)) words.push_back(std::move(w));
    std::vector<std::string> tail;
    int used = 0;
    for (auto it = words.rbegin(); it != words.rend(); ++it)
    {
        const int wt = static_cast<int>(tokenizer_.countTokens(*it));
        if (used + wt > budget) break;
        used += wt;
        tail.insert(tail.begin(), *it);
    }
    if (tail.empty()) return {};
    std::string t;
    for (const auto& w : tail) t += (t.empty() ? "" : " ") + w;
    return {Segment{t, used, false}};
}

std::string Chunker::join(const std::vector<Segment>& segs)
{
    std::string out;
    for (std::size_t i = 0; i < segs.size(); ++i)
    {
        if (i > 0) out += segs[i].paragraphStart ? "\n\n" : " ";
        out += segs[i].text;
    }
    return out;
}

std::vector<Chunk> Chunker::split(const std::string& text) const
{
    // 1. segments no longer than (chunk - overlap) so an overlap prefix always fits.
    const int pieceBudget = chunkTokens_ - overlapTokens_;
    std::vector<Segment> segs;
    for (auto& s : segment(text))
    {
        if (s.tokens > pieceBudget)
            splitLongSegment(s, pieceBudget, segs);
        else
            segs.push_back(std::move(s));
    }

    // 2. greedy packing with overlap.
    std::vector<Chunk> chunks;
    std::vector<Segment> current;
    int currentTokens = 0;
    int freshInCurrent = 0; // segments that are not overlap copies

    auto emit = [&]()
    {
        Chunk c;
        c.index = static_cast<int>(chunks.size());
        c.text = join(current);
        c.tokenCount = currentTokens;
        chunks.push_back(std::move(c));
    };

    for (std::size_t i = 0; i < segs.size(); ++i)
    {
        const Segment& s = segs[i];
        if (currentTokens + s.tokens > chunkTokens_ && freshInCurrent > 0)
        {
            emit();
            // Overlap: whole trailing sentences if they fit, else trailing words.
            std::vector<Segment> overlap;
            int ot = 0;
            for (auto it = current.rbegin(); it != current.rend(); ++it)
            {
                if (ot + it->tokens > overlapTokens_) break;
                ot += it->tokens;
                overlap.insert(overlap.begin(), *it);
            }
            if (overlap.empty() && overlapTokens_ > 0)
            {
                overlap = wordTail(current, overlapTokens_);
                ot = overlap.empty() ? 0 : overlap[0].tokens;
            }
            current = std::move(overlap);
            currentTokens = ot;
            freshInCurrent = 0;
            if (!current.empty()) current.front().paragraphStart = false;
        }
        current.push_back(s);
        currentTokens += s.tokens;
        ++freshInCurrent;
    }
    if (freshInCurrent > 0) emit();
    return chunks;
}
