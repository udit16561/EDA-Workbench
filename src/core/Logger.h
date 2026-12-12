#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace eda {

enum class LogLevel { Debug = 0, Info, Warn, Error };
const char* toString(LogLevel level) noexcept;

struct LogField {
    std::string key;
    std::string value;
    bool quoted = true;  // false for numbers/booleans so the JSON stays typed
};

inline LogField field(std::string key, std::string value) { return {std::move(key), std::move(value), true}; }
inline LogField field(std::string key, const char* value) { return {std::move(key), value, true}; }
LogField field(std::string key, double value);
LogField field(std::string key, std::int64_t value);
inline LogField field(std::string key, int value) { return field(std::move(key), static_cast<std::int64_t>(value)); }
inline LogField field(std::string key, std::uint64_t value) {
    return field(std::move(key), static_cast<std::int64_t>(value));
}

struct LogRecord {
    std::string timestampUtc;  // ISO-8601 with milliseconds
    LogLevel level;
    std::string component;
    std::string message;
    std::vector<LogField> fields;
    std::uint32_t threadId;

    std::string toJson() const;  // one JSON object, no trailing newline
};

// Thread-safe structured logger writing JSON Lines. Never logs dataset contents;
// callers log identifiers, sizes, timings and error messages only.
class Logger {
public:
    using Sink = std::function<void(const LogRecord&)>;

    static Logger& instance();

    void setMinLevel(LogLevel level);
    // Returns false (and keeps logging to other sinks) if the file cannot be opened.
    bool openFile(const std::filesystem::path& path);
    void closeFile();
    std::filesystem::path filePath() const;
    void setStderrEnabled(bool enabled);
    int addSink(Sink sink);
    void removeSink(int id);

    void log(LogLevel level, std::string_view component, std::string_view message,
             std::initializer_list<LogField> fields = {});

private:
    Logger() = default;
    mutable std::mutex mutex_;
    LogLevel minLevel_ = LogLevel::Info;
    std::ofstream file_;
    std::filesystem::path filePath_;
    bool stderrEnabled_ = false;
    std::vector<std::pair<int, Sink>> sinks_;
    int nextSinkId_ = 1;
};

inline void logDebug(std::string_view c, std::string_view m, std::initializer_list<LogField> f = {}) {
    Logger::instance().log(LogLevel::Debug, c, m, f);
}
inline void logInfo(std::string_view c, std::string_view m, std::initializer_list<LogField> f = {}) {
    Logger::instance().log(LogLevel::Info, c, m, f);
}
inline void logWarn(std::string_view c, std::string_view m, std::initializer_list<LogField> f = {}) {
    Logger::instance().log(LogLevel::Warn, c, m, f);
}
inline void logError(std::string_view c, std::string_view m, std::initializer_list<LogField> f = {}) {
    Logger::instance().log(LogLevel::Error, c, m, f);
}

std::string jsonEscape(std::string_view s);

}  // namespace eda
