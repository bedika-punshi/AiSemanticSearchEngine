#include <gtest/gtest.h>

#include "chunking/Chunker.h"
#include "util/Text.h"

namespace
{
const Tokenizer& tok()
{
    static Tokenizer t = []
    {
        Tokenizer tk;
        if (!tk.loadVocab(std::string(SSE_SOURCE_DIR) + "/models/vocab.txt")) throw std::runtime_error("vocab");
        return tk;
    }();
    return t;
}

std::string numberedSentences(int n)
{
    std::string s;
    for (int i = 0; i < n; ++i)
        s += "Sentence number " + std::to_string(i) + " talks about vector search and embeddings. ";
    return s;
}

bool contains(const std::string& h, const std::string& n) { return h.find(n) != std::string::npos; }
} // namespace

TEST(Chunker, SentenceSplitting)
{
    EXPECT_EQ(Chunker::splitSentences("Hello world. This is A test! Is it? yes."),
              (std::vector<std::string>{"Hello world.", "This is A test!", "Is it? yes."}));
    // decimals, abbreviations followed by lower case, and URLs do not split
    EXPECT_EQ(Chunker::splitSentences("Pi is 3.14 approx. e.g. this stays. See example.com now."),
              (std::vector<std::string>{"Pi is 3.14 approx. e.g. this stays.", "See example.com now."}));
    EXPECT_EQ(Chunker::splitSentences("line one\nline two"), (std::vector<std::string>{"line one", "line two"}));
    EXPECT_EQ(
        Chunker::splitSentences("\xE4\xBD\xA0\xE5\xA5\xBD\xE3\x80\x82\xE5\x86\x8D\xE8\xA7\x81\xEF\xBC\x81"),
        (std::vector<std::string>{"\xE4\xBD\xA0\xE5\xA5\xBD\xE3\x80\x82", "\xE5\x86\x8D\xE8\xA7\x81\xEF\xBC\x81"}));
    EXPECT_EQ(Chunker::splitSentences("He said \"Stop.\" Then left."),
              (std::vector<std::string>{"He said \"Stop.\"", "Then left."}));
}

TEST(Chunker, ShortAndEmptyText)
{
    Chunker c(tok(), 200, 50);
    EXPECT_TRUE(c.split("").empty());
    EXPECT_TRUE(c.split("  \n\n ").empty());
    const auto one = c.split("A short document.");
    ASSERT_EQ(one.size(), 1u);
    EXPECT_EQ(one[0].text, "A short document.");
    EXPECT_EQ(one[0].index, 0);
    EXPECT_EQ(one[0].tokenCount, static_cast<int>(tok().countTokens("A short document.")));
}

TEST(Chunker, RespectsBudgetAndOverlapsOnSentenceBoundaries)
{
    Chunker c(tok(), 200, 50);
    const std::string text = numberedSentences(60);
    const auto chunks = c.split(text);
    ASSERT_GT(chunks.size(), 3u);
    for (std::size_t i = 0; i < chunks.size(); ++i)
    {
        EXPECT_EQ(chunks[i].index, static_cast<int>(i));
        EXPECT_LE(chunks[i].tokenCount, 200);
        EXPECT_EQ(chunks[i].tokenCount, static_cast<int>(tok().countTokens(chunks[i].text)));
        // every chunk starts and ends on a sentence boundary
        EXPECT_EQ(chunks[i].text.rfind("Sentence number", 0), 0u) << chunks[i].text;
        EXPECT_EQ(chunks[i].text.back(), '.');
    }
    // overlap: chunk i+1 starts with the last sentence(s) of chunk i, <= 50 tokens
    for (std::size_t i = 0; i + 1 < chunks.size(); ++i)
    {
        const std::string firstSentence = Chunker::splitSentences(chunks[i + 1].text).front();
        EXPECT_TRUE(contains(chunks[i].text, firstSentence));
        EXPECT_LE(static_cast<int>(tok().countTokens(firstSentence)), 50);
    }
    // nothing lost: every sentence appears in some chunk
    for (const auto& s : Chunker::splitSentences(text))
    {
        bool found = false;
        for (const auto& ch : chunks) found = found || contains(ch.text, s);
        EXPECT_TRUE(found) << s;
    }
}

TEST(Chunker, ZeroOverlapProducesDisjointChunks)
{
    Chunker c(tok(), 64, 0);
    const auto chunks = c.split(numberedSentences(20));
    int total = 0;
    for (const auto& ch : chunks) total += ch.tokenCount;
    EXPECT_EQ(total, static_cast<int>(tok().countTokens(numberedSentences(20))));
}

TEST(Chunker, LongSentenceIsSplitAtWordsWithWordOverlap)
{
    std::string longSentence;
    for (int i = 0; i < 400; ++i) longSentence += "word" + std::to_string(i % 10) + " ";
    Chunker c(tok(), 100, 20);
    const auto chunks = c.split(longSentence);
    ASSERT_GT(chunks.size(), 1u);
    for (const auto& ch : chunks) EXPECT_LE(ch.tokenCount, 100);
    // overlap exists even without sentence boundaries
    const auto lastWordsOf0 = chunks[0].text.substr(chunks[0].text.size() - 12);
    EXPECT_TRUE(contains(chunks[1].text.substr(0, 200), text::trim(lastWordsOf0).substr(0, 5)));
}

TEST(Chunker, PathologicalTokenWithoutSpaces)
{
    Chunker c(tok(), 32, 8);
    const auto chunks = c.split(std::string(500, '!'));
    ASSERT_FALSE(chunks.empty());
    int total = 0;
    for (const auto& ch : chunks)
    {
        EXPECT_LE(ch.tokenCount, 32);
        total += ch.tokenCount;
    }
    EXPECT_GE(total, 500);
}

TEST(Chunker, ParagraphBreaksArePreservedInsideChunks)
{
    Chunker c(tok(), 200, 50);
    const auto chunks = c.split("First paragraph here.\n\nSecond paragraph here.");
    ASSERT_EQ(chunks.size(), 1u);
    EXPECT_EQ(chunks[0].text, "First paragraph here.\n\nSecond paragraph here.");
}

TEST(Chunker, InvalidParametersThrow)
{
    EXPECT_THROW(Chunker(tok(), 100, 100), std::invalid_argument);
    EXPECT_THROW(Chunker(tok(), 4, 0), std::invalid_argument);
}
