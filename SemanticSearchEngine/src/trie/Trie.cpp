#include "trie/Trie.h"

#include <algorithm>

void Trie::insert(const std::string& key, const std::string& display, double weight)
{
    if (key.empty()) return;
    Node* n = &root_;
    for (unsigned char c : key)
    {
        auto& child = n->children[c];
        if (!child) child = std::make_unique<Node>();
        n = child.get();
    }
    if (n->entry >= 0)
    {
        entries_[static_cast<size_t>(n->entry)].weight += weight;
        return;
    }
    n->entry = static_cast<int>(entries_.size());
    entries_.push_back({display, weight});
}

void Trie::build() { buildNode(root_); }

void Trie::buildNode(Node& n)
{
    std::vector<int> candidates;
    if (n.entry >= 0) candidates.push_back(n.entry);
    for (auto& [c, child] : n.children)
    {
        buildNode(*child);
        candidates.insert(candidates.end(), child->top.begin(), child->top.end());
    }
    const auto better = [this](int a, int b)
    {
        const auto& ea = entries_[static_cast<size_t>(a)];
        const auto& eb = entries_[static_cast<size_t>(b)];
        return ea.weight != eb.weight ? ea.weight > eb.weight : ea.text < eb.text;
    };
    const size_t keep = std::min(kTopK, candidates.size());
    std::partial_sort(candidates.begin(), candidates.begin() + static_cast<long>(keep), candidates.end(), better);
    candidates.resize(keep);
    n.top = std::move(candidates);
}

std::vector<Trie::Suggestion> Trie::complete(const std::string& prefix, std::size_t limit) const
{
    const Node* n = &root_;
    for (unsigned char c : prefix)
    {
        const auto it = n->children.find(c);
        if (it == n->children.end()) return {};
        n = it->second.get();
    }
    std::vector<Suggestion> out;
    for (int idx : n->top)
    {
        if (out.size() >= limit) break;
        out.push_back(entries_[static_cast<size_t>(idx)]);
    }
    return out;
}
