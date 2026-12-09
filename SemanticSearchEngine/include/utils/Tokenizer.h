#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

// BERT WordPiece tokenizer matching HuggingFace `tokenizers` for uncased BERT
// vocabularies (BertNormalizer{clean_text, handle_chinese_chars, strip_accents,
// lowercase} + BertPreTokenizer + WordPiece{max_input_chars_per_word=100}).
//
// Unicode handling (NFD, general categories, full case mapping) uses ICU.
// After loadVocab() the object is immutable: every method is const and safe
// to call from many threads at once.
class Tokenizer
{
public:
    struct Encoding
    {
        std::vector<int64_t> inputIds;      // [CLS] ... [SEP]
        std::vector<int64_t> attentionMask; // all 1 (no padding)
        std::vector<int64_t> tokenTypeIds;  // all 0
    };

    Tokenizer() = default;

    // Loads vocab.txt (one token per line, id = line number). Returns false on failure.
    bool loadVocab(const std::string& vocabPath);
    bool isLoaded() const { return !vocab_.empty(); }

    // Normalised, pre-tokenised words (exposed for tests).
    std::vector<std::string> basicTokenize(const std::string& text) const;

    // WordPiece token strings, no special tokens.
    std::vector<std::string> tokenize(const std::string& text) const;

    // WordPiece ids, no special tokens.
    std::vector<int64_t> tokenizeToIds(const std::string& text) const;

    // [CLS] ids [SEP], truncated so the total length is <= maxLength. Not padded.
    Encoding encode(const std::string& text, std::size_t maxLength) const;

    // Number of WordPiece tokens (no special tokens).
    std::size_t countTokens(const std::string& text) const;

    int64_t clsId() const { return clsId_; }
    int64_t sepId() const { return sepId_; }
    int64_t padId() const { return padId_; }
    int64_t unkId() const { return unkId_; }

private:
    std::unordered_map<std::string, int64_t> vocab_;
    int64_t clsId_ = 101, sepId_ = 102, padId_ = 0, unkId_ = 100;
    static constexpr std::size_t kMaxInputCharsPerWord = 100;

    // Appends the WordPiece pieces of one pre-tokenised word.
    void wordPiece(const std::string& word, std::vector<std::string>* pieces, std::vector<int64_t>* ids) const;
    void run(const std::string& text, std::vector<std::string>* pieces, std::vector<int64_t>* ids) const;
};
