#include <gtest/gtest.h>

#include <fstream>
#include <nlohmann/json.hpp>
#include <thread>

#include "utils/Tokenizer.h"

namespace
{
const std::string kVocab = std::string(SSE_SOURCE_DIR) + "/models/vocab.txt";

const Tokenizer& tokenizer()
{
    static Tokenizer t = []
    {
        Tokenizer tk;
        if (!tk.loadVocab(kVocab)) throw std::runtime_error("cannot load " + kVocab);
        return tk;
    }();
    return t;
}

struct GoldenCase
{
    std::string text;
    std::vector<int64_t> ids;
};

std::vector<GoldenCase> loadGolden()
{
    std::ifstream in(std::string(SSE_TEST_DATA_DIR) + "/tokenizer_golden.jsonl");
    std::vector<GoldenCase> cases;
    std::string line;
    while (std::getline(in, line))
    {
        if (line.empty()) continue;
        const auto j = nlohmann::json::parse(line);
        cases.push_back({j.at("text").get<std::string>(), j.at("ids").get<std::vector<int64_t>>()});
    }
    return cases;
}

std::string printable(const std::string& s)
{
    std::string out;
    for (unsigned char c : s.substr(0, 80))
    {
        if (c < 0x20)
            out += "\\x" + std::to_string(c);
        else
            out.push_back(static_cast<char>(c));
    }
    return out;
}
} // namespace

// Compares with HuggingFace `tokenizers` output (scripts/make_tokenizer_golden.py).
TEST(TokenizerGolden, MatchesHuggingFaceOnAllCases)
{
    const auto cases = loadGolden();
    ASSERT_GE(cases.size(), 200u) << "golden file must have at least 200 strings";
    int mismatches = 0;
    for (const auto& c : cases)
    {
        const auto enc = tokenizer().encode(c.text, 1u << 20); // no truncation
        if (enc.inputIds != c.ids)
        {
            ++mismatches;
            ADD_FAILURE() << "mismatch for: \"" << printable(c.text) << "\" (" << enc.inputIds.size() << " vs "
                          << c.ids.size() << " ids)";
        }
    }
    EXPECT_EQ(mismatches, 0) << "out of " << cases.size();
}

TEST(Tokenizer, NormalisesAccentsCaseAndPunctuation)
{
    EXPECT_EQ(tokenizer().basicTokenize("Café, NAÏVE!"), (std::vector<std::string>{"cafe", ",", "naive", "!"}));
    EXPECT_EQ(tokenizer().basicTokenize("你好"), (std::vector<std::string>{"\xE4\xBD\xA0", "\xE5\xA5\xBD"}));
    EXPECT_EQ(tokenizer().tokenize("unaffable"), (std::vector<std::string>{"una", "##ffa", "##ble"}));
}

TEST(Tokenizer, LongWordsBecomeUnknown)
{
    const auto ids = tokenizer().tokenizeToIds(std::string(101, 'a'));
    ASSERT_EQ(ids.size(), 1u);
    EXPECT_EQ(ids[0], tokenizer().unkId());
}

TEST(Tokenizer, EncodeTruncatesWithoutPadding)
{
    const auto enc = tokenizer().encode("one two three four five six", 5);
    ASSERT_EQ(enc.inputIds.size(), 5u);
    EXPECT_EQ(enc.inputIds.front(), tokenizer().clsId());
    EXPECT_EQ(enc.inputIds.back(), tokenizer().sepId());
    EXPECT_EQ(enc.attentionMask, std::vector<int64_t>(5, 1));
    const auto shortEnc = tokenizer().encode("hi", 256);
    EXPECT_EQ(shortEnc.inputIds.size(), 3u); // [CLS] hi [SEP], real length
    EXPECT_EQ(tokenizer().countTokens("hello world"), 2u);
}

TEST(Tokenizer, ConcurrentUseGivesIdenticalResults)
{
    const std::string text = "Thread-safe tokenisation: déjà vu, 東京, emoji 🚀 and punctuation!";
    const auto expected = tokenizer().tokenizeToIds(text);
    std::vector<std::thread> threads;
    std::atomic<int> failures{0};
    for (int t = 0; t < 8; ++t)
    {
        threads.emplace_back(
            [&]
            {
                for (int i = 0; i < 200; ++i)
                    if (tokenizer().tokenizeToIds(text) != expected) ++failures;
            });
    }
    for (auto& th : threads) th.join();
    EXPECT_EQ(failures.load(), 0);
}
