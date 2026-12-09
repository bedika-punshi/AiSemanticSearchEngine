#include <gtest/gtest.h>

#include <atomic>
#include <string>
#include <thread>
#include <vector>

#include "cache/LruCache.h"

namespace
{
struct FakeClock
{
    LruCache<int, int>::Clock::time_point t{};
    std::function<LruCache<int, int>::Clock::time_point()> fn()
    {
        return [this] { return t; };
    }
};
} // namespace

TEST(LruCache, EvictsLeastRecentlyUsed)
{
    LruCache<int, int> c(2, std::chrono::milliseconds(0));
    c.put(1, 10);
    c.put(2, 20);
    EXPECT_EQ(c.get(1), 10); // 1 is now most recent
    c.put(3, 30);            // evicts 2
    EXPECT_FALSE(c.get(2));
    EXPECT_EQ(c.get(1), 10);
    EXPECT_EQ(c.get(3), 30);
    const auto s = c.stats();
    EXPECT_EQ(s.evictions, 1u);
    EXPECT_EQ(s.hits, 3u);
    EXPECT_EQ(s.misses, 1u);
    EXPECT_EQ(s.size, 2u);
    EXPECT_DOUBLE_EQ(s.hitRate(), 0.75);
}

TEST(LruCache, PutUpdatesExistingKey)
{
    LruCache<int, int> c(2, std::chrono::milliseconds(0));
    c.put(1, 10);
    c.put(1, 11);
    EXPECT_EQ(c.get(1), 11);
    EXPECT_EQ(c.stats().size, 1u);
}

TEST(LruCache, EntriesExpireAfterTtl)
{
    FakeClock clock;
    LruCache<int, int> c(10, std::chrono::milliseconds(100), clock.fn());
    c.put(1, 10);
    clock.t += std::chrono::milliseconds(99);
    EXPECT_EQ(c.get(1), 10);
    clock.t += std::chrono::milliseconds(1);
    EXPECT_FALSE(c.get(1));
    EXPECT_EQ(c.stats().expired, 1u);
    EXPECT_EQ(c.stats().size, 0u);
}

TEST(LruCache, ClearInvalidatesAndRejectsStalePuts)
{
    LruCache<int, int> c(10, std::chrono::milliseconds(0));
    c.put(1, 10);
    const auto epoch = c.epoch();      // a search starts computing...
    c.clear();                         // ...the index changes...
    EXPECT_FALSE(c.put(2, 20, epoch)); // ...so its result must not be cached
    EXPECT_FALSE(c.get(1));
    EXPECT_FALSE(c.get(2));
    EXPECT_TRUE(c.put(2, 20, c.epoch()));
    const auto s = c.stats();
    EXPECT_EQ(s.invalidations, 1u);
    EXPECT_EQ(s.staleRejected, 1u);
}

TEST(LruCache, ZeroCapacityDisables)
{
    LruCache<int, int> c(0, std::chrono::milliseconds(0));
    EXPECT_FALSE(c.put(1, 1));
    EXPECT_FALSE(c.get(1));
}

TEST(LruCache, ConcurrentAccessKeepsInvariants)
{
    LruCache<int, std::string> c(64, std::chrono::milliseconds(0));
    std::atomic<bool> bad{false};
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t)
        threads.emplace_back(
            [&, t]
            {
                for (int i = 0; i < 20000; ++i)
                {
                    const int k = (i * 7 + t) % 200;
                    if (auto v = c.get(k); v && *v != std::to_string(k)) bad = true;
                    c.put(k, std::to_string(k));
                    if (i % 5000 == 0 && t == 0) c.clear();
                }
            });
    for (auto& th : threads) th.join();
    EXPECT_FALSE(bad.load());
    const auto s = c.stats();
    EXPECT_LE(s.size, 64u);
    EXPECT_EQ(s.hits + s.misses, 8u * 20000u);
}
