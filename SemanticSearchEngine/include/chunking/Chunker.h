#pragma once

#include <string>
#include <vector>

#include "utils/Tokenizer.h"

struct Chunk
{
    int index = 0;          // 0-based position within the document
    std::string text;       // chunk text (used for embedding, keyword search and snippets)
    int tokenCount = 0;     // WordPiece tokens, excluding [CLS]/[SEP]
};

// Splits documents into overlapping chunks of at most `chunkTokens` WordPiece
// tokens. Boundaries prefer paragraphs, then lines, then sentences; a single
// sentence longer than the budget is split at word boundaries. Each chunk after
// the first starts with up to `overlapTokens` tokens copied from the end of the
// previous chunk (whole sentences when they fit, otherwise trailing words).
//
// Stateless after construction: safe to share across threads.
class Chunker
{
public:
    Chunker(const Tokenizer& tokenizer, int chunkTokens = 200, int overlapTokens = 50);

    std::vector<Chunk> split(const std::string& text) const;

    // Sentence/line segmentation used by split(); exposed for tests.
    static std::vector<std::string> splitSentences(const std::string& paragraph);

    int chunkTokens() const { return chunkTokens_; }
    int overlapTokens() const { return overlapTokens_; }

private:
    struct Segment
    {
        std::string text;
        int tokens = 0;
        bool paragraphStart = false; // joined with "\n\n" instead of " "
    };

    std::vector<Segment> segment(const std::string& text) const;
    void splitLongSegment(const Segment& seg, int budget, std::vector<Segment>& out) const;
    std::vector<Segment> wordTail(const std::vector<Segment>& chunk, int budget) const;
    static std::string join(const std::vector<Segment>& segs);

    const Tokenizer& tokenizer_;
    int chunkTokens_;
    int overlapTokens_;
};
