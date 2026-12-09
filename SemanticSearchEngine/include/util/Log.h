#pragma once

#include <sstream>
#include <string>

// Minimal thread-safe logger: one line per call, written atomically to stderr.
namespace logging
{
enum class Level
{
    Debug = 0,
    Info = 1,
    Warn = 2,
    Error = 3
};

void setLevel(Level level);
Level level();
void write(Level level, const std::string& component, const std::string& message);

// Current time as ISO-8601 UTC with milliseconds, e.g. 2026-01-31T12:00:00.123Z.
std::string utcTimestamp();

// Parses "debug" / "info" / "warn" / "error" (case-insensitive); defaults to Info.
Level parseLevel(const std::string& s);
} // namespace logging

#define SSE_LOG(lvl, component, expr)                                                                                  \
    do                                                                                                                 \
    {                                                                                                                  \
        if (static_cast<int>(lvl) >= static_cast<int>(::logging::level()))                                             \
        {                                                                                                              \
            std::ostringstream sse_log_os_;                                                                            \
            sse_log_os_ << expr;                                                                                       \
            ::logging::write(lvl, component, sse_log_os_.str());                                                       \
        }                                                                                                              \
    } while (0)

#define LOG_DEBUG(component, expr) SSE_LOG(::logging::Level::Debug, component, expr)
#define LOG_INFO(component, expr) SSE_LOG(::logging::Level::Info, component, expr)
#define LOG_WARN(component, expr) SSE_LOG(::logging::Level::Warn, component, expr)
#define LOG_ERROR(component, expr) SSE_LOG(::logging::Level::Error, component, expr)
