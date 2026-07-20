#pragma once

#include <string>
#include <vector>
#include <unordered_map>

class Tokenizer
{
public:
    Tokenizer() = default;

    // Load vocabulary from vocab.txt. Returns true if successful.
    bool loadVocab(const std::string& vocabPath);

    // Tokenize text and populate the input arrays, adding special tokens [CLS] and [SEP].
    // Truncates or pads to maxLength.
    void tokenize(const std::string& text, 
                  std::vector<int64_t>& inputIds, 
                  std::vector<int64_t>& attentionMask, 
                  std::vector<int64_t>& tokenTypeIds, 
                  size_t maxLength = 256);

private:
    std::unordered_map<std::string, int64_t> vocab_;
    
    // Helper to tokenize a single word into WordPiece subwords
    std::vector<std::string> tokenizeWord(const std::string& word);
    
    // Clean and split text into punctuation and whitespace-delimited words
    std::vector<std::string> preTokenize(const std::string& text);
};
