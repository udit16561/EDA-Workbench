#include "core/CancellationToken.h"

namespace eda {

CancellationToken::CancellationToken() : state_(std::make_shared<State>()) {}

void CancellationToken::requestCancel() {
    // Callbacks run while holding the lock. This guarantees that once
    // removeCallback() returns, the callback is neither running nor will run,
    // so it can safely reference objects owned by the registering scope (for
    // example a DuckDB connection that is about to be closed).
    // Contract: callbacks are short, non-blocking and never touch this token.
    std::lock_guard lock(state_->mutex);
    if (state_->cancelled.exchange(true, std::memory_order_acq_rel)) return;
    for (auto& [id, cb] : state_->callbacks) cb();
    state_->callbacks.clear();
}

bool CancellationToken::isCancelled() const noexcept {
    return state_->cancelled.load(std::memory_order_acquire);
}

CancellationToken::CallbackId CancellationToken::onCancel(std::function<void()> callback) const {
    {
        std::lock_guard lock(state_->mutex);
        if (!state_->cancelled.load(std::memory_order_acquire)) {
            const CallbackId id = state_->nextId++;
            state_->callbacks.emplace(id, std::move(callback));
            return id;
        }
    }
    callback();  // already cancelled: run immediately on the registering thread
    return 0;
}

void CancellationToken::removeCallback(CallbackId id) const {
    if (id == 0) return;
    std::lock_guard lock(state_->mutex);
    state_->callbacks.erase(id);
}

ScopedCancelCallback::ScopedCancelCallback(const CancellationToken* token, std::function<void()> callback)
    : token_(token) {
    if (token_) id_ = token_->onCancel(std::move(callback));
}

ScopedCancelCallback::~ScopedCancelCallback() {
    if (token_) token_->removeCallback(id_);
}

}  // namespace eda
