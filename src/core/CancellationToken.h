#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace eda {

// Cooperative cancellation shared between a job's owner and the code running it.
//
// - Cheap to copy (shared state).
// - requestCancel() is idempotent and thread-safe.
// - onCancel() registers a callback used to *actively* interrupt blocking work,
//   e.g. duckdb_interrupt() on the connection executing a query. If the token is
//   already cancelled the callback runs immediately on the registering thread.
// - Callbacks run at most once, outside the internal lock.
class CancellationToken {
public:
    using CallbackId = std::uint64_t;

    CancellationToken();

    void requestCancel();
    bool isCancelled() const noexcept;

    CallbackId onCancel(std::function<void()> callback) const;
    void removeCallback(CallbackId id) const;

private:
    struct State {
        std::atomic<bool> cancelled{false};
        std::mutex mutex;
        std::unordered_map<CallbackId, std::function<void()>> callbacks;
        CallbackId nextId = 1;
    };
    std::shared_ptr<State> state_;
};

// RAII registration of a cancellation callback for the duration of a scope.
class ScopedCancelCallback {
public:
    ScopedCancelCallback(const CancellationToken* token, std::function<void()> callback);
    ~ScopedCancelCallback();
    ScopedCancelCallback(const ScopedCancelCallback&) = delete;
    ScopedCancelCallback& operator=(const ScopedCancelCallback&) = delete;

private:
    const CancellationToken* token_ = nullptr;
    CancellationToken::CallbackId id_ = 0;
};

}  // namespace eda
