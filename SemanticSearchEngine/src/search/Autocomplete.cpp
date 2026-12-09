#include "search/Autocomplete.h"

#include <algorithm>
#include <cctype>
#include <unordered_map>
#include <unordered_set>

#include "database/Database.h"
#include "search/SearchService.h"
#include "util/Log.h"

namespace
{
const std::unordered_set<std::string>& stopWords()
{
    static const std::unordered_set<std::string> words = {
        "the",   "and",   "for",   "are",   "but",   "not",    "you",   "all",   "any",   "can",   "had",  "her",
        "was",   "one",   "our",   "out",   "has",   "him",    "his",   "how",   "its",   "may",   "new",  "now",
        "old",   "see",   "two",   "way",   "who",   "did",    "get",   "let",   "say",   "she",   "too",  "use",
        "that",  "with",  "have",  "this",  "will",  "your",   "from",  "they",  "been",  "were",  "said", "each",
        "which", "their", "there", "what",  "about", "would",  "these", "other", "into",  "than",  "then", "them",
        "some",  "could", "when",  "where", "while", "also",   "more",  "most",  "such",  "only",  "over", "very",
        "just",  "like",  "does",  "doesn", "don",   "should", "being", "here",  "after", "before"};
    return words;
}
} // namespace

Autocomplete::Autocomplete(Database& db, std::size_t maxTerms)
    : db_(db), maxTerms_(maxTerms), trie_(std::make_shared<Trie>())
{
}

std::vector<std::string> Autocomplete::terms(const std::string& text)
{
    std::vector<std::string> out;
    std::string cur;
    auto flush = [&]
    {
        if (cur.size() >= 3 && cur.size() <= 32 &&
            !std::all_of(cur.begin(), cur.end(), [](unsigned char c) { return std::isdigit(c); }) &&
            !stopWords().count(cur))
            out.push_back(cur);
        cur.clear();
    };
    for (unsigned char c : text)
    {
        if (std::isalnum(c) || c >= 0x80)
            cur += static_cast<char>(std::tolower(c));
        else
            flush();
    }
    flush();
    return out;
}

void Autocomplete::rebuild()
{
    // Term frequency counted once per chunk (a chunk-level document frequency).
    std::unordered_map<std::string, double> freq;
    db_.forEachChunkText(
        [&](const std::string& text)
        {
            auto words = terms(text);
            std::sort(words.begin(), words.end());
            words.erase(std::unique(words.begin(), words.end()), words.end());
            for (auto& w : words) freq[w] += 1;
        });
    std::vector<std::pair<std::string, double>> ranked(freq.begin(), freq.end());
    if (ranked.size() > maxTerms_)
    {
        std::nth_element(ranked.begin(), ranked.begin() + static_cast<long>(maxTerms_), ranked.end(),
                         [](const auto& a, const auto& b) { return a.second > b.second; });
        ranked.resize(maxTerms_);
    }

    auto trie = std::make_shared<Trie>();
    for (const auto& [w, f] : ranked) trie->insert(w, w, f);
    // Titles rank above single words with the same prefix: weight = 1 + most frequent term.
    double maxFreq = 0;
    for (const auto& [w, f] : ranked) maxFreq = std::max(maxFreq, f);
    for (const auto& title : db_.allTitles())
    {
        const std::string key = SearchService::normalizeQuery(title);
        if (!key.empty()) trie->insert(key, title, maxFreq + 1);
    }
    trie->build();
    {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        trie_ = std::move(trie);
    }
    LOG_DEBUG("autocomplete", "rebuilt trie with " << entries() << " entries");
}

std::vector<Trie::Suggestion> Autocomplete::suggest(const std::string& prefix, std::size_t limit)
{
    // One request rebuilds after a change; the others keep serving the old trie.
    if (stale_.load() && rebuildMutex_.try_lock())
    {
        std::lock_guard<std::mutex> guard(rebuildMutex_, std::adopt_lock);
        if (stale_.exchange(false))
        {
            try
            {
                rebuild();
            }
            catch (...)
            {
                stale_.store(true);
                throw;
            }
        }
    }
    std::shared_ptr<const Trie> trie;
    {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        trie = trie_;
    }
    return trie->complete(SearchService::normalizeQuery(prefix), limit);
}

std::size_t Autocomplete::entries() const
{
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return trie_->size();
}
