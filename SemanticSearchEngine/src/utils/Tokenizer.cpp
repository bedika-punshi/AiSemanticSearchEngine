#include "utils/Tokenizer.h"

#include <unicode/normalizer2.h>
#include <unicode/uchar.h>
#include <unicode/ustring.h>
#include <unicode/utf16.h>

#include <fstream>
#include <stdexcept>

#include "util/Utf8.h"

namespace
{
// HF BertNormalizer::is_whitespace: \t \n \r or the Unicode White_Space property.
bool isWhitespace(char32_t c)
{
    return c == '\t' || c == '\n' || c == '\r' || u_isUWhiteSpace(static_cast<UChar32>(c));
}

// HF BertNormalizer::is_control: "Other" categories (Cc, Cf, Cn, Co, Cs) except \t \n \r.
bool isControl(char32_t c)
{
    if (c == '\t' || c == '\n' || c == '\r') return false;
    switch (u_charType(static_cast<UChar32>(c)))
    {
        case U_CONTROL_CHAR:
        case U_FORMAT_CHAR:
        case U_UNASSIGNED:
        case U_PRIVATE_USE_CHAR:
        case U_SURROGATE: return true;
        default: return false;
    }
}

// HF tokenizers' is_chinese_char ranges (note: 0x2B920, not 0x2B820, in the Rust implementation).
bool isChineseChar(char32_t c)
{
    return (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x3400 && c <= 0x4DBF) || (c >= 0x20000 && c <= 0x2A6DF) ||
           (c >= 0x2A700 && c <= 0x2B73F) || (c >= 0x2B740 && c <= 0x2B81F) || (c >= 0x2B920 && c <= 0x2CEAF) ||
           (c >= 0xF900 && c <= 0xFAFF) || (c >= 0x2F800 && c <= 0x2FA1F);
}

// HF BertPreTokenizer::is_bert_punc: ASCII punctuation or Unicode P* categories.
bool isPunctuation(char32_t c)
{
    if ((c >= 33 && c <= 47) || (c >= 58 && c <= 64) || (c >= 91 && c <= 96) || (c >= 123 && c <= 126)) return true;
    return u_ispunct(static_cast<UChar32>(c));
}

const icu::Normalizer2& nfd()
{
    UErrorCode status = U_ZERO_ERROR;
    const icu::Normalizer2* n = icu::Normalizer2::getNFDInstance(status);
    if (U_FAILURE(status) || !n) throw std::runtime_error("ICU NFD normalizer unavailable");
    return *n;
}

// Full (context-free) lower-case mapping of a single code point, like Rust char::to_lowercase.
void appendLower(char32_t c, std::vector<char32_t>& out)
{
    if (c < 0x80)
    {
        out.push_back((c >= 'A' && c <= 'Z') ? c + 32 : c);
        return;
    }
    UChar src[2];
    int32_t srcLen = 0;
    UBool err = false;
    U16_APPEND(src, srcLen, 2, static_cast<UChar32>(c), err);
    if (err)
    {
        out.push_back(c); // not a valid code point
        return;
    }
    UChar dst[8];
    UErrorCode status = U_ZERO_ERROR;
    // Lower-casing one isolated code point: no surrounding context, so no final-sigma rule.
    const int32_t n = u_strToLower(dst, 8, src, srcLen, "", &status);
    if (U_FAILURE(status) || n <= 0)
    {
        out.push_back(c);
        return;
    }
    for (int32_t i = 0; i < n;)
    {
        UChar32 cp;
        U16_NEXT(dst, i, n, cp);
        out.push_back(static_cast<char32_t>(cp));
    }
}

// BertNormalizer: clean text -> pad CJK -> NFD + drop Mn -> lowercase.
std::vector<char32_t> normalize(const std::string& text)
{
    const std::vector<char32_t> in = utf8::decode(text);

    // 1+2. clean_text and handle_chinese_chars
    std::vector<char32_t> cleaned;
    cleaned.reserve(in.size() + 8);
    bool ascii = true;
    for (char32_t c : in)
    {
        if (c == 0 || c == 0xFFFD || isControl(c)) continue;
        if (isWhitespace(c))
        {
            cleaned.push_back(' ');
            continue;
        }
        if (isChineseChar(c))
        {
            cleaned.push_back(' ');
            cleaned.push_back(c);
            cleaned.push_back(' ');
            ascii = false;
            continue;
        }
        if (c >= 0x80) ascii = false;
        cleaned.push_back(c);
    }

    // 3. strip_accents: NFD, then remove non-spacing marks (Mn)
    std::vector<char32_t> stripped;
    if (ascii)
    {
        stripped = std::move(cleaned);
    }
    else
    {
        icu::UnicodeString us;
        for (char32_t c : cleaned) us.append(static_cast<UChar32>(c));
        UErrorCode status = U_ZERO_ERROR;
        const icu::UnicodeString decomposed = nfd().normalize(us, status);
        if (U_FAILURE(status)) throw std::runtime_error("ICU NFD normalisation failed");
        stripped.reserve(static_cast<std::size_t>(decomposed.length()));
        for (int32_t i = 0; i < decomposed.length();)
        {
            const UChar32 cp = decomposed.char32At(i);
            i += U16_LENGTH(cp);
            if (u_charType(cp) == U_NON_SPACING_MARK) continue;
            stripped.push_back(static_cast<char32_t>(cp));
        }
    }

    // 4. lowercase
    std::vector<char32_t> lowered;
    lowered.reserve(stripped.size());
    for (char32_t c : stripped) appendLower(c, lowered);
    return lowered;
}
} // namespace

bool Tokenizer::loadVocab(const std::string& vocabPath)
{
    std::ifstream file(vocabPath);
    if (!file.is_open()) return false;

    std::unordered_map<std::string, int64_t> vocab;
    std::string line;
    int64_t id = 0;
    while (std::getline(file, line))
    {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        vocab.emplace(line, id++);
    }
    if (vocab.empty()) return false;

    auto idOf = [&vocab](const char* tok, int64_t fallback)
    {
        auto it = vocab.find(tok);
        return it == vocab.end() ? fallback : it->second;
    };
    clsId_ = idOf("[CLS]", 101);
    sepId_ = idOf("[SEP]", 102);
    padId_ = idOf("[PAD]", 0);
    unkId_ = idOf("[UNK]", 100);
    vocab_ = std::move(vocab);
    return true;
}

std::vector<std::string> Tokenizer::basicTokenize(const std::string& text) const
{
    const std::vector<char32_t> norm = normalize(text);
    std::vector<std::string> words;
    std::string current;
    auto flush = [&]()
    {
        if (!current.empty())
        {
            words.push_back(std::move(current));
            current.clear();
        }
    };
    for (char32_t c : norm)
    {
        if (isWhitespace(c))
        {
            flush();
        }
        else if (isPunctuation(c))
        {
            flush();
            std::string p;
            utf8::append(p, c);
            words.push_back(std::move(p));
        }
        else
        {
            utf8::append(current, c);
        }
    }
    flush();
    return words;
}

void Tokenizer::wordPiece(const std::string& word, std::vector<std::string>* pieces, std::vector<int64_t>* ids) const
{
    // Byte offsets of code point boundaries.
    std::vector<std::size_t> bounds;
    bounds.reserve(word.size() + 1);
    for (std::size_t i = 0; i < word.size(); ++i)
    {
        if ((static_cast<unsigned char>(word[i]) & 0xC0) != 0x80) bounds.push_back(i);
    }
    bounds.push_back(word.size());
    const std::size_t nChars = bounds.size() - 1;

    auto emitUnk = [&]()
    {
        if (pieces) pieces->push_back("[UNK]");
        if (ids) ids->push_back(unkId_);
    };
    if (nChars > kMaxInputCharsPerWord)
    {
        emitUnk();
        return;
    }

    std::vector<std::pair<std::string, int64_t>> found;
    std::size_t start = 0;
    std::string candidate;
    while (start < nChars)
    {
        std::size_t end = nChars;
        bool matched = false;
        while (start < end)
        {
            candidate.clear();
            if (start > 0) candidate = "##";
            candidate.append(word, bounds[start], bounds[end] - bounds[start]);
            auto it = vocab_.find(candidate);
            if (it != vocab_.end())
            {
                found.emplace_back(candidate, it->second);
                matched = true;
                break;
            }
            --end;
        }
        if (!matched)
        {
            emitUnk(); // whole word becomes a single [UNK], as in HF
            return;
        }
        start = end;
    }
    for (auto& [tok, id] : found)
    {
        if (pieces) pieces->push_back(std::move(tok));
        if (ids) ids->push_back(id);
    }
}

void Tokenizer::run(const std::string& text, std::vector<std::string>* pieces, std::vector<int64_t>* ids) const
{
    if (vocab_.empty()) throw std::logic_error("Tokenizer used before loadVocab()");
    for (const auto& word : basicTokenize(text)) wordPiece(word, pieces, ids);
}

std::vector<std::string> Tokenizer::tokenize(const std::string& text) const
{
    std::vector<std::string> out;
    run(text, &out, nullptr);
    return out;
}

std::vector<int64_t> Tokenizer::tokenizeToIds(const std::string& text) const
{
    std::vector<int64_t> out;
    run(text, nullptr, &out);
    return out;
}

std::size_t Tokenizer::countTokens(const std::string& text) const { return tokenizeToIds(text).size(); }

Tokenizer::Encoding Tokenizer::encode(const std::string& text, std::size_t maxLength) const
{
    if (maxLength < 2) throw std::invalid_argument("maxLength must be >= 2");
    std::vector<int64_t> ids = tokenizeToIds(text);
    if (ids.size() > maxLength - 2) ids.resize(maxLength - 2);

    Encoding e;
    e.inputIds.reserve(ids.size() + 2);
    e.inputIds.push_back(clsId_);
    e.inputIds.insert(e.inputIds.end(), ids.begin(), ids.end());
    e.inputIds.push_back(sepId_);
    e.attentionMask.assign(e.inputIds.size(), 1);
    e.tokenTypeIds.assign(e.inputIds.size(), 0);
    return e;
}
