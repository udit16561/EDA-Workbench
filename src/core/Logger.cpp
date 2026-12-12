#include "core/Logger.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <functional>
#include <iostream>
#include <thread>

namespace eda {

const char* toString(LogLevel level) noexcept {
    switch (level) {
        case LogLevel::Debug: return "debug";
        case LogLevel::Info: return "info";
        case LogLevel::Warn: return "warn";
        case LogLevel::Error: return "error";
    }
    return "unknown";
}

LogField field(std::string key, double value) {
    if (!std::isfinite(value)) return {std::move(key), "null", false};
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.6g", value);
    return {std::move(key), buf, false};
}

LogField field(std::string key, std::int64_t value) {
    return {std::move(key), std::to_string(value), false};
}

std::string jsonEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += ch;  // UTF-8 passes through unchanged
                }
        }
    }
    return out;
}

static std::string utcNowIso() {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const auto ms = duration_cast<milliseconds>(now.time_since_epoch()).count() % 1000;
    const std::time_t t = system_clock::to_time_t(now);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", tm.tm_year + 1900, tm.tm_mon + 1,
                  tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, static_cast<int>(ms));
    return buf;
}

std::string LogRecord::toJson() const {
    std::string out = "{\"ts\":\"" + timestampUtc + "\",\"level\":\"" + toString(level) + "\",\"component\":\"" +
                      jsonEscape(component) + "\",\"msg\":\"" + jsonEscape(message) +
                      "\",\"thread\":" + std::to_string(threadId);
    for (const auto& f : fields) {
        out += ",\"" + jsonEscape(f.key) + "\":";
        out += f.quoted ? "\"" + jsonEscape(f.value) + "\"" : f.value;
    }
    out += "}";
    return out;
}

Logger& Logger::instance() {
    static Logger logger;
    return logger;
}

void Logger::setMinLevel(LogLevel level) {
    std::lock_guard lock(mutex_);
    minLevel_ = level;
}

bool Logger::openFile(const std::filesystem::path& path) {
    std::lock_guard lock(mutex_);
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    file_.close();
    file_.open(path, std::ios::out | std::ios::app | std::ios::binary);
    filePath_ = file_.is_open() ? path : std::filesystem::path{};
    return file_.is_open();
}

void Logger::closeFile() {
    std::lock_guard lock(mutex_);
    file_.close();
    filePath_.clear();
}

std::filesystem::path Logger::filePath() const {
    std::lock_guard lock(mutex_);
    return filePath_;
}

void Logger::setStderrEnabled(bool enabled) {
    std::lock_guard lock(mutex_);
    stderrEnabled_ = enabled;
}

int Logger::addSink(Sink sink) {
    std::lock_guard lock(mutex_);
    const int id = nextSinkId_++;
    sinks_.emplace_back(id, std::move(sink));
    return id;
}

void Logger::removeSink(int id) {
    std::lock_guard lock(mutex_);
    std::erase_if(sinks_, [id](const auto& p) { return p.first == id; });
}

void Logger::log(LogLevel level, std::string_view component, std::string_view message,
                 std::initializer_list<LogField> fields) {
    {
        std::lock_guard lock(mutex_);
        if (level < minLevel_) return;
    }
    LogRecord rec{utcNowIso(),
                  level,
                  std::string(component),
                  std::string(message),
                  std::vector<LogField>(fields),
                  static_cast<std::uint32_t>(std::hash<std::thread::id>{}(std::this_thread::get_id()) & 0xffffffffu)};
    const std::string line = rec.toJson();

    std::lock_guard lock(mutex_);
    if (file_.is_open()) {
        file_ << line << '\n';
        file_.flush();  // log volume is low; durability matters more for crash diagnosis
    }
    if (stderrEnabled_) std::cerr << line << '\n';
    for (const auto& [id, sink] : sinks_) sink(rec);
}

}  // namespace eda
