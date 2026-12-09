#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

// Prefix tree over UTF-8 bytes with a weight per stored entry. complete() returns
// the highest-weighted entries under a prefix. Each node caches the best entries of
// its subtree (up to kTopK), so a lookup costs O(prefix length) after build().
//
// Not internally synchronised: build once, then share read-only (see Autocomplete).
class Trie
{
public:
    struct Suggestion
    {
        std::string text; // display form
        double weight = 0;
    };

    static constexpr std::size_t kTopK = 16;

    // `key` is what prefixes match against (e.g. lower-cased); `display` is returned.
    // Inserting the same key again adds the weights.
    void insert(const std::string& key, const std::string& display, double weight);

    // Computes the per-node top lists. Call after the last insert, before complete().
    void build();

    std::vector<Suggestion> complete(const std::string& prefix, std::size_t limit) const;

    std::size_t size() const { return entries_.size(); }

private:
    struct Node
    {
        std::unordered_map<unsigned char, std::unique_ptr<Node>> children;
        int entry = -1;         // index into entries_ if a key ends here
        std::vector<int> top;   // best entries in this subtree, best first
    };
    void buildNode(Node& n);

    Node root_;
    std::vector<Suggestion> entries_;
};
