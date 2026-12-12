#include "core/Status.h"

namespace eda {

const char* toString(ErrorCode code) noexcept {
    switch (code) {
        case ErrorCode::Ok: return "Ok";
        case ErrorCode::InvalidArgument: return "InvalidArgument";
        case ErrorCode::NotFound: return "NotFound";
        case ErrorCode::IoError: return "IoError";
        case ErrorCode::QueryError: return "QueryError";
        case ErrorCode::Cancelled: return "Cancelled";
        case ErrorCode::OutOfMemory: return "OutOfMemory";
        case ErrorCode::Internal: return "Internal";
    }
    return "Unknown";
}

std::string Status::toString() const {
    if (isOk()) return "Ok";
    return std::string(eda::toString(code_)) + ": " + message_;
}

Status Status::withContext(const std::string& context) const {
    if (isOk()) return *this;
    return {code_, context + ": " + message_};
}

}  // namespace eda
