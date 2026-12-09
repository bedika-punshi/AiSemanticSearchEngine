#include "monitor/FileWatcher.h"

#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <filesystem>
#include <stdexcept>
#include <unordered_map>

#include "indexing/Scanner.h"
#include "util/Log.h"
#include "util/Text.h"

#ifdef __linux__
#include <sys/inotify.h>
#endif

namespace fs = std::filesystem;

FileWatcher::Mode FileWatcher::parseMode(const std::string& s)
{
    const std::string m = text::toLower(s);
    if (m == "auto") return Mode::Auto;
    if (m == "inotify") return Mode::Inotify;
    if (m == "poll") return Mode::Poll;
    if (m == "off" || m == "none") return Mode::Off;
    throw std::invalid_argument("WATCH_MODE must be auto, inotify, poll or off (got '" + s + "')");
}

bool FileWatcher::inotifyAvailable()
{
#ifdef __linux__
    return true;
#else
    return false;
#endif
}

FileWatcher::FileWatcher(std::string root, const ParserRegistry& registry, Mode mode, int intervalMs,
                         std::vector<std::string> excludeDirs, std::function<void()> onChange)
    : root_(normalizePath(root)), registry_(registry), mode_(mode), intervalMs_(intervalMs),
      excludeDirs_(std::move(excludeDirs)), onChange_(std::move(onChange))
{
    if (intervalMs_ < 10) throw std::invalid_argument("watch interval must be >= 10 ms");
    if (mode_ == Mode::Inotify && !inotifyAvailable())
        throw std::invalid_argument("WATCH_MODE=inotify is only available on Linux; use poll");
}

FileWatcher::~FileWatcher() { stop(); }

std::string FileWatcher::activeMode() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return active_;
}

void FileWatcher::setActive(const std::string& mode)
{
    std::lock_guard<std::mutex> lock(mutex_);
    active_ = mode;
}

void FileWatcher::start()
{
    if (thread_.joinable() || mode_ == Mode::Off) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = false;
    }
    const bool useInotify = mode_ == Mode::Inotify || (mode_ == Mode::Auto && inotifyAvailable());
    if (useInotify)
    {
        if (::pipe(wakeFd_) != 0) throw std::runtime_error("pipe() failed");
        setActive("inotify");
        thread_ = std::thread([this] { inotifyLoop(); });
    }
    else
    {
        setActive("poll");
        thread_ = std::thread([this] { pollLoop(); });
    }
    LOG_INFO("watcher", "watching " << root_ << " (" << activeMode() << ", " << intervalMs_ << " ms)");
}

void FileWatcher::stop()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    cv_.notify_all();
    if (wakeFd_[1] >= 0)
    {
        const char c = 'x';
        [[maybe_unused]] auto n = ::write(wakeFd_[1], &c, 1);
    }
    if (thread_.joinable()) thread_.join();
    for (int& fd : wakeFd_)
    {
        if (fd >= 0) ::close(fd);
        fd = -1;
    }
    setActive("off");
}

bool FileWatcher::waitStop(int ms)
{
    std::unique_lock<std::mutex> lock(mutex_);
    return cv_.wait_for(lock, std::chrono::milliseconds(ms), [this] { return stop_; });
}

std::map<std::string, std::pair<long long, long long>> FileWatcher::snapshot() const
{
    std::map<std::string, std::pair<long long, long long>> out;
    try
    {
        for (const auto& f : scanDirectory(root_, registry_, excludeDirs_).files) out[f.path] = {f.size, f.mtimeNs};
    }
    catch (const std::exception& e)
    {
        LOG_WARN("watcher", e.what());
    }
    return out;
}

void FileWatcher::pollLoop()
{
    auto previous = snapshot();
    while (!waitStop(intervalMs_))
    {
        auto current = snapshot();
        if (current != previous)
        {
            previous = std::move(current);
            ++signalled_;
            onChange_();
        }
    }
}

#ifdef __linux__
void FileWatcher::inotifyLoop()
{
    const int fd = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (fd < 0)
    {
        LOG_ERROR("watcher", "inotify_init1 failed; falling back to polling");
        setActive("poll");
        pollLoop();
        return;
    }
    constexpr uint32_t kMask = IN_CREATE | IN_DELETE | IN_CLOSE_WRITE | IN_MOVED_FROM | IN_MOVED_TO | IN_ATTRIB |
                               IN_DELETE_SELF | IN_MOVE_SELF | IN_ONLYDIR;
    std::unordered_map<int, std::string> dirs;
    auto addTree = [&](const std::string& dir)
    {
        std::error_code ec;
        auto add = [&](const std::string& d)
        {
            const int wd = ::inotify_add_watch(fd, d.c_str(), kMask);
            if (wd >= 0)
                dirs[wd] = d;
            else
                LOG_WARN("watcher", "cannot watch " << d << " (raise fs.inotify.max_user_watches?)");
        };
        add(dir);
        for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
             !ec && it != end; it.increment(ec))
        {
            const std::string name = it->path().filename().string();
            if (!name.empty() && name[0] == '.')
            {
                if (it->is_directory(ec)) it.disable_recursion_pending();
                continue;
            }
            if (it->is_directory(ec)) add(it->path().string());
        }
    };
    addTree(root_);

    alignas(struct inotify_event) char buf[16 * 1024];
    bool pending = false;
    auto lastEvent = std::chrono::steady_clock::now();
    for (;;)
    {
        pollfd fds[2] = {{fd, POLLIN, 0}, {wakeFd_[0], POLLIN, 0}};
        // Short timeout while a change is pending, so we notice when it goes quiet.
        const int timeout = pending ? std::max(10, intervalMs_ / 4) : -1;
        const int n = ::poll(fds, 2, timeout);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stop_) break;
        }
        if (n > 0 && (fds[0].revents & POLLIN))
        {
            ssize_t len;
            while ((len = ::read(fd, buf, sizeof buf)) > 0)
            {
                for (char* p = buf; p < buf + len;)
                {
                    auto* ev = reinterpret_cast<struct inotify_event*>(p);
                    p += sizeof(struct inotify_event) + ev->len;
                    const std::string name = ev->len ? ev->name : "";
                    // IN_Q_OVERFLOW (events lost) has no name and falls through to "pending".
                    if (ev->mask & IN_IGNORED)
                    {
                        dirs.erase(ev->wd);
                        continue;
                    }
                    if (!name.empty() && name[0] == '.') continue; // editor temp files, hidden dirs
                    if ((ev->mask & IN_ISDIR) && (ev->mask & (IN_CREATE | IN_MOVED_TO)))
                    {
                        auto it = dirs.find(ev->wd);
                        if (it != dirs.end()) addTree(it->second + "/" + name);
                    }
                    pending = true;
                    lastEvent = std::chrono::steady_clock::now();
                }
            }
            if (len < 0 && errno == EINVAL) LOG_WARN("watcher", "inotify read buffer too small");
        }
        if (pending && std::chrono::steady_clock::now() - lastEvent >= std::chrono::milliseconds(intervalMs_))
        {
            pending = false;
            ++signalled_;
            onChange_();
        }
    }
    ::close(fd);
}
#else
void FileWatcher::inotifyLoop() { pollLoop(); } // unreachable: start() never picks inotify here
#endif
