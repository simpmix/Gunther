#include "gunther/common/logger.h"

#include <chrono>
#include <cstdarg>
#include <cstdio>

namespace gunther {

namespace {
u64 nowEpochMs() {
    auto now = std::chrono::system_clock::now().time_since_epoch();
    return static_cast<u64>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}
} // namespace

Logger& Logger::instance() {
    static Logger inst;
    return inst;
}

void Logger::setMinLevel(LogLevel level) {
    minLevel_.store(level, std::memory_order_relaxed);
}

LogLevel Logger::minLevel() const {
    return minLevel_.load(std::memory_order_relaxed);
}

void Logger::setCallback(LogCallback cb) {
    std::lock_guard<std::mutex> lock(mutex_);
    callback_ = std::move(cb);
}

void Logger::log(LogLevel level, const char* category, const std::string& message) {
    if (static_cast<u8>(level) < static_cast<u8>(minLevel_.load(std::memory_order_relaxed))) {
        return;
    }
    LogEntry entry;
    LogCallback cbCopy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        entry.seq = nextSeq_++;
        entry.timestampMs = nowEpochMs();
        entry.level = level;
        entry.category = category ? category : "core";
        entry.message = message;
        ring_.push_back(entry);
        while (ring_.size() > kMaxEntries) {
            ring_.pop_front();
        }
        cbCopy = callback_;
    }
    if (cbCopy) {
        cbCopy(entry);
    }
}

void Logger::logf(LogLevel level, const char* category, const char* fmt, ...) {
    if (static_cast<u8>(level) < static_cast<u8>(minLevel_.load(std::memory_order_relaxed))) {
        return;
    }
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    log(level, category, std::string(buf));
}

std::vector<LogEntry> Logger::recent(std::size_t maxCount) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<LogEntry> out;
    if (ring_.empty()) return out;
    std::size_t count = ring_.size() < maxCount ? ring_.size() : maxCount;
    out.reserve(count);
    auto it = ring_.end() - static_cast<std::ptrdiff_t>(count);
    for (; it != ring_.end(); ++it) {
        out.push_back(*it);
    }
    return out;
}

std::vector<LogEntry> Logger::since(u64 lastSeq, std::size_t maxCount) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<LogEntry> out;
    for (const auto& e : ring_) {
        if (e.seq > lastSeq) {
            out.push_back(e);
            if (out.size() >= maxCount) break;
        }
    }
    return out;
}

void Logger::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    ring_.clear();
}

const char* logLevelName(LogLevel level) {
    switch (level) {
        case LogLevel::Trace: return "TRACE";
        case LogLevel::Debug: return "DEBUG";
        case LogLevel::Info:  return "INFO";
        case LogLevel::Warn:  return "WARN";
        case LogLevel::Error: return "ERROR";
    }
    return "INFO";
}

} // namespace gunther
