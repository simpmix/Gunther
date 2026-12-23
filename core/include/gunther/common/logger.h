#pragma once

#include "gunther/common/types.h"

#include <atomic>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace gunther {

enum class LogLevel : u8 {
    Trace = 0,
    Debug = 1,
    Info = 2,
    Warn = 3,
    Error = 4,
};

struct LogEntry {
    u64 seq = 0;
    u64 timestampMs = 0;
    LogLevel level = LogLevel::Info;
    std::string category;
    std::string message;
};

using LogCallback = std::function<void(const LogEntry&)>;

class Logger {
public:
    static Logger& instance();

    void setMinLevel(LogLevel level);
    LogLevel minLevel() const;

    void setCallback(LogCallback cb);
    void log(LogLevel level, const char* category, const std::string& message);
    void logf(LogLevel level, const char* category, const char* fmt, ...);

    std::vector<LogEntry> recent(std::size_t maxCount = 200) const;
    std::vector<LogEntry> since(u64 lastSeq, std::size_t maxCount = 200) const;
    void clear();

private:
    Logger() = default;

    std::atomic<LogLevel> minLevel_{LogLevel::Info};
    mutable std::mutex mutex_;
    std::deque<LogEntry> ring_;
    LogCallback callback_;
    u64 nextSeq_ = 1;
    static constexpr std::size_t kMaxEntries = 1024;
};

const char* logLevelName(LogLevel level);

#define LOG_TRACE(cat, ...) ::gunther::Logger::instance().logf(::gunther::LogLevel::Trace, cat, __VA_ARGS__)
#define LOG_DEBUG(cat, ...) ::gunther::Logger::instance().logf(::gunther::LogLevel::Debug, cat, __VA_ARGS__)
#define LOG_INFO(cat, ...)  ::gunther::Logger::instance().logf(::gunther::LogLevel::Info,  cat, __VA_ARGS__)
#define LOG_WARN(cat, ...)  ::gunther::Logger::instance().logf(::gunther::LogLevel::Warn,  cat, __VA_ARGS__)
#define LOG_ERROR(cat, ...) ::gunther::Logger::instance().logf(::gunther::LogLevel::Error, cat, __VA_ARGS__)

} // namespace gunther
