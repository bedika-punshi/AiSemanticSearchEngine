#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <list>
#include <mutex>
#include <optional>
#include <unordered_map>

struct CacheStats
{
    std::uint64_t hits = 0;
    std::uint64_t misses = 0; // includes expired entries
    std::uint64_t expired = 0;
    std::uint64_t evictions = 0; // dropped because the cache was full
    std::uint64_t invalidations = 0;
    std::uint64_t staleRejected = 0; // put() of a value computed before an invalidation
    std::size_t size = 0;
    std::size_t capacity = 0;

    double hitRate() const
    {
        return hits + misses ? static_cast<double>(hits) / static_cast<double>(hits + misses) : 0.0;
    }
};

// Thread-safe least-recently-used cache with a per-entry time-to-live.
//
// Invalidation and in-flight computations: callers read epoch() before computing
// a value and pass it to put(); if clear() ran in between, the value may reflect
// the old data and is not stored.
//
// capacity 0 disables the cache (get always misses, put does nothing).
template <typename K, typename V, typename Hash = std::hash<K>>
class LruCache
{
public:
    using Clock = std::chrono::steady_clock;

    LruCache(std::size_t capacity, std::chrono::milliseconds ttl, std::function<Clock::time_point()> now = Clock::now)
        : capacity_(capacity), ttl_(ttl), now_(std::move(now))
    {
    }

    std::optional<V> get(const K& key)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = map_.find(key);
        if (it == map_.end())
        {
            ++stats_.misses;
            return std::nullopt;
        }
        if (ttl_.count() > 0 && now_() >= it->second->expires)
        {
            order_.erase(it->second);
            map_.erase(it);
            ++stats_.expired;
            ++stats_.misses;
            return std::nullopt;
        }
        order_.splice(order_.begin(), order_, it->second); // most recently used first
        ++stats_.hits;
        return it->second->value;
    }

    std::uint64_t epoch() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return epoch_;
    }

    // Stores the value unless the cache was cleared after `epochAtStart`.
    bool put(const K& key, V value, std::uint64_t epochAtStart)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (capacity_ == 0) return false;
        if (epochAtStart != epoch_)
        {
            ++stats_.staleRejected;
            return false;
        }
        const auto expires = now_() + ttl_;
        if (auto it = map_.find(key); it != map_.end())
        {
            it->second->value = std::move(value);
            it->second->expires = expires;
            order_.splice(order_.begin(), order_, it->second);
            return true;
        }
        if (map_.size() >= capacity_)
        {
            map_.erase(order_.back().key);
            order_.pop_back();
            ++stats_.evictions;
        }
        order_.push_front(Entry{key, std::move(value), expires});
        map_[key] = order_.begin();
        return true;
    }

    bool put(const K& key, V value) { return put(key, std::move(value), epoch()); }

    void clear()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        map_.clear();
        order_.clear();
        ++epoch_;
        ++stats_.invalidations;
    }

    CacheStats stats() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        CacheStats s = stats_;
        s.size = map_.size();
        s.capacity = capacity_;
        return s;
    }

private:
    struct Entry
    {
        K key;
        V value;
        Clock::time_point expires;
    };

    const std::size_t capacity_;
    const std::chrono::milliseconds ttl_;
    const std::function<Clock::time_point()> now_;
    mutable std::mutex mutex_;
    std::list<Entry> order_;
    std::unordered_map<K, typename std::list<Entry>::iterator, Hash> map_;
    std::uint64_t epoch_ = 0;
    CacheStats stats_;
};
