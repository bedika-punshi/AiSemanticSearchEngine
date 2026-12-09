#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class ParserRegistry;

// Watches the documents directory and calls onChange() (debounced) when files are
// created, modified, moved or deleted. It only signals; the incremental scan that
// follows decides what actually changed.
//
//  inotify : Linux. Watches every directory recursively; new sub-directories are
//            added as they appear. Events are debounced by `intervalMs` of quiet.
//  poll    : any platform. Every `intervalMs` lists the tree (path, size, mtime)
//            and compares it with the previous listing.
//  auto    : inotify where available, otherwise poll.
class FileWatcher
{
public:
    enum class Mode
    {
        Auto,
        Inotify,
        Poll,
        Off
    };
    static Mode parseMode(const std::string& s); // throws std::invalid_argument
    static bool inotifyAvailable();

    FileWatcher(std::string root, const ParserRegistry& registry, Mode mode, int intervalMs,
                std::vector<std::string> excludeDirs, std::function<void()> onChange);
    ~FileWatcher();

    FileWatcher(const FileWatcher&) = delete;
    FileWatcher& operator=(const FileWatcher&) = delete;

    void start();
    void stop();
    std::string activeMode() const; // "inotify", "poll" or "off"
    long long changesSignalled() const { return signalled_.load(); }

private:
    void pollLoop();
    void inotifyLoop();
    bool waitStop(int ms); // true if stop was requested
    void setActive(const std::string& mode);
    std::map<std::string, std::pair<long long, long long>> snapshot() const;

    std::string root_;
    const ParserRegistry& registry_;
    Mode mode_;
    int intervalMs_;
    std::vector<std::string> excludeDirs_;
    std::function<void()> onChange_;

    std::string active_ = "off";
    std::thread thread_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    bool stop_ = false;
    int wakeFd_[2] = {-1, -1}; // self-pipe to interrupt poll() on the inotify fd
    std::atomic<long long> signalled_{0};
};
