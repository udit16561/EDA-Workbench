#include "core/Paths.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace eda {

bool longPathsEnabled() {
#ifdef _WIN32
    // The app's manifest allows long paths; this also needs the Windows setting (LongPathsEnabled).
    using Fn = BOOLEAN(NTAPI*)();
    static const bool enabled = [] {
        const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        const auto fn = ntdll ? reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlAreLongPathsEnabled"))) : nullptr;
        return fn && fn();
    }();
    return enabled;
#else
    return true;
#endif
}

Status checkPathLength(const std::filesystem::path& path, std::size_t extra, bool longPaths) {
    constexpr std::size_t kMaxPath = 259;  // MAX_PATH without the final NUL
    if (longPaths) return Status::ok();
    std::error_code ec;
    const auto absolute = std::filesystem::absolute(path, ec);
    const std::size_t n = (ec ? path : absolute).wstring().size() + extra;
    if (n <= kMaxPath) return Status::ok();
    const auto name = path.filename().u8string();
    return {ErrorCode::InvalidArgument, "the path of '" + std::string(name.begin(), name.end()) + "' is too long for this PC (" + std::to_string(n) +
                                            " characters; Windows allows " + std::to_string(kMaxPath) +
                                            "). Move it to a folder with a shorter path, or ask your administrator to turn on long paths in Windows."};
}

}  // namespace eda
