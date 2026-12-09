#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <vector>

#include "trie/Trie.h"

class Database;

// Query suggestions from a Trie of document titles and frequent terms in the
// indexed text. Readers share the current Trie under a std::shared_mutex; after
// the index changes, the next request rebuilds a new Trie off-lock and swaps it in,
// while concurrent requests keep using the old one.
class Autocomplete
{
public:
    explicit Autocomplete(Database& db, std::size_t maxTerms = 50000);

    void markStale() { stale_.store(true); }
    std::vector<Trie::Suggestion> suggest(const std::string& prefix, std::size_t limit);
    void rebuild();
    std::size_t entries() const;

    // Lower-cases ASCII letters and splits on anything that is not a letter, digit or
    // a UTF-8 byte; keeps words of 3..32 bytes that are not stop words or numbers.
    static std::vector<std::string> terms(const std::string& text);

private:
    Database& db_;
    std::size_t maxTerms_;
    mutable std::shared_mutex mutex_;
    std::shared_ptr<const Trie> trie_;
    std::atomic<bool> stale_{true};
    std::mutex rebuildMutex_;
};
