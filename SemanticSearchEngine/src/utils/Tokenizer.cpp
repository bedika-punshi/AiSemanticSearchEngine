#include "utils/Tokenizer.h"
#include <fstream>
#include <sstream>
#include <cctype>
#include <algorithm>
#include <iostream>

bool Tokenizer::loadVocab(const std::string& vocabPath)
{
    std::ifstream file(vocabPath);
    if (!file.is_open())
    {
        return false;
    }

    vocab_.clear();
    std::string line;
    int64_t id = 0;
    while (std::getline(file, line))
    {
        // Strip trailing carriage returns if file has Windows line endings
        if (!line.empty() && line.back() == '\r')
        {
            line.pop_back();
        }
        vocab_[line] = id++;
    }

    file.close();
    return true;
}

std::vector<std::string> Tokenizer::preTokenize(const std::string& text)
{
    std::vector<std::string> words;
    std::string current;
    for (size_t i = 0; i < text.length(); ++i)
    {
        unsigned char c = text[i];
        if (std::isspace(c))
        {
            if (!current.empty())
            {
                words.push_back(current);
                current.clear();
            }
        }
        else if (std::ispunct(c))
        {
            if (!current.empty())
            {
                words.push_back(current);
                current.clear();
            }
            words.push_back(std::string(1, c));
        }
        else
        {
            current.push_back(std::tolower(c));
        }
    }
    if (!current.empty())
    {
        words.push_back(current);
    }
    return words;
}

std::vector<std::string> Tokenizer::tokenizeWord(const std::string& word)
{
    std::vector<std::string> subwords;
    size_t start = 0;
    while (start < word.length())
    {
        size_t end = word.length();
        std::string curSubword = "";
        bool match = false;
        while (start < end)
        {
            std::string substr = word.substr(start, end - start);
            if (start > 0)
            {
                substr = "##" + substr;
            }
            if (vocab_.count(substr) > 0)
            {
                curSubword = substr;
                match = true;
                break;
            }
            end--;
        }
        if (!match)
        {
            return {"[UNK]"};
        }
        subwords.push_back(curSubword);
        start = end;
    }
    return subwords;
}

void Tokenizer::tokenize(const std::string& text, 
                          std::vector<int64_t>& inputIds, 
                          std::vector<int64_t>& attentionMask, 
                          std::vector<int64_t>& tokenTypeIds, 
                          size_t maxLength)
{
    inputIds.clear();
    attentionMask.clear();
    tokenTypeIds.clear();

    if (vocab_.empty())
    {
        return;
    }

    int64_t clsId = vocab_.count("[CLS]") ? vocab_["[CLS]"] : 101;
    int64_t sepId = vocab_.count("[SEP]") ? vocab_["[SEP]"] : 102;
    int64_t padId = vocab_.count("[PAD]") ? vocab_["[PAD]"] : 0;
    int64_t unkId = vocab_.count("[UNK]") ? vocab_["[UNK]"] : 100;

    inputIds.push_back(clsId);
    attentionMask.push_back(1);
    tokenTypeIds.push_back(0);

    std::vector<std::string> words = preTokenize(text);

    for (const auto& word : words)
    {
        std::vector<std::string> subwords = tokenizeWord(word);
        for (const auto& subword : subwords)
        {
            if (inputIds.size() >= maxLength - 1)
            {
                break;
            }
            int64_t id = vocab_.count(subword) ? vocab_[subword] : unkId;
            inputIds.push_back(id);
            attentionMask.push_back(1);
            tokenTypeIds.push_back(0);
        }
        if (inputIds.size() >= maxLength - 1)
        {
            break;
        }
    }

    inputIds.push_back(sepId);
    attentionMask.push_back(1);
    tokenTypeIds.push_back(0);

    while (inputIds.size() < maxLength)
    {
        inputIds.push_back(padId);
        attentionMask.push_back(0);
        tokenTypeIds.push_back(0);
    }
}
