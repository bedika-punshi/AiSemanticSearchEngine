#include "util/Log.h"

#include <atomic>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <mutex>

#include "util/Text.h"

namespace logging
{
namespace
{
std::atomic<int> gLevel{static_cast<int>(Level::Info)};
std::mutex gMutex;

const char* name(Level l)
{
    switch (l)
    {
        case Level::Debug: return "DEBUG";
        case Level::Info: return "INFO ";
        case Level::Warn: return "WARN ";
        case Level::Error: return "ERROR";
    }
    return "?";
}
} // namespace

void setLevel(Level level) { gLevel.store(static_cast<int>(level)); }
Level level() { return static_cast<Level>(gLevel.load()); }

Level parseLevel(const std::string& s)
{
    const std::string l = text::toLower(s);
    if (l == "debug") return Level::Debug;
    if (l == "warn" || l == "warning") return Level::Warn;
    if (l == "error") return Level::Error;
    return Level::Info;
}

std::string utcTimestamp()
{
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
    std::tm tm{};
    gmtime_r(&t, &tm);
    std::ostringstream os;
    os << std::put_time(&tm, "%Y-%m-%dT%H:%M:%S") << '.' << std::setw(3) << std::setfill('0') << ms << 'Z';
    return os.str();
}

void write(Level level, const std::string& component, const std::string& message)
{
    std::ostringstream line;
    line << utcTimestamp() << ' ' << name(level) << " [" << component << "] " << message << '\n';
    std::lock_guard<std::mutex> lock(gMutex);
    std::cerr << line.str();
}
} // namespace logging
