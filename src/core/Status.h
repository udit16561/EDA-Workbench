#pragma once

#include <cassert>
#include <optional>
#include <string>
#include <utility>
#include <variant>

namespace eda {

// Error categories surfaced to callers and to the UI. Cancelled is a distinct
// outcome, not a failure, so the UI can report it as such.
enum class ErrorCode {
    Ok = 0,
    InvalidArgument,
    NotFound,
    IoError,
    QueryError,
    Cancelled,
    OutOfMemory,
    Internal,
};

const char* toString(ErrorCode code) noexcept;

class [[nodiscard]] Status {
public:
    Status() = default;
    Status(ErrorCode code, std::string message) : code_(code), message_(std::move(message)) {}

    static Status ok() { return {}; }
    static Status cancelled(std::string message = "Operation cancelled") {
        return {ErrorCode::Cancelled, std::move(message)};
    }

    bool isOk() const noexcept { return code_ == ErrorCode::Ok; }
    bool isCancelled() const noexcept { return code_ == ErrorCode::Cancelled; }
    ErrorCode code() const noexcept { return code_; }
    const std::string& message() const noexcept { return message_; }
    std::string toString() const;

    // Prefix context to the message ("while importing x: <original>").
    Status withContext(const std::string& context) const;

private:
    ErrorCode code_ = ErrorCode::Ok;
    std::string message_;
};

// Minimal expected<T, Status> for C++20 (std::expected is C++23).
template <typename T>
class [[nodiscard]] Result {
public:
    Result(T value) : storage_(std::move(value)) {}  // NOLINT(implicit)
    Result(Status status) : storage_(std::move(status)) {  // NOLINT(implicit)
        assert(!std::get<Status>(storage_).isOk() && "Result constructed from OK status without a value");
    }

    bool isOk() const noexcept { return std::holds_alternative<T>(storage_); }
    explicit operator bool() const noexcept { return isOk(); }

    const T& value() const& { return std::get<T>(storage_); }
    T& value() & { return std::get<T>(storage_); }
    T&& value() && { return std::get<T>(std::move(storage_)); }
    const T& operator*() const& { return value(); }
    T& operator*() & { return value(); }
    T&& operator*() && { return std::move(*this).value(); }
    const T* operator->() const { return &value(); }
    T* operator->() { return &value(); }

    Status status() const { return isOk() ? Status::ok() : std::get<Status>(storage_); }

private:
    std::variant<T, Status> storage_;
};

}  // namespace eda

#define EDA_RETURN_IF_ERROR(expr)                 \
    do {                                          \
        ::eda::Status eda_status__ = (expr);      \
        if (!eda_status__.isOk()) return eda_status__; \
    } while (0)

#define EDA_CONCAT_INNER_(a, b) a##b
#define EDA_CONCAT_(a, b) EDA_CONCAT_INNER_(a, b)
#define EDA_ASSIGN_OR_RETURN_IMPL_(tmp, lhs, expr) \
    auto tmp = (expr);                             \
    if (!tmp.isOk()) return tmp.status();          \
    lhs = std::move(tmp).value()
#define EDA_ASSIGN_OR_RETURN(lhs, expr) \
    EDA_ASSIGN_OR_RETURN_IMPL_(EDA_CONCAT_(eda_result__, __LINE__), lhs, expr)
