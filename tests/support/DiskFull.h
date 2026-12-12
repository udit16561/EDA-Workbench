#pragma once
// A full disk without administrator rights (docs/TEST_PLAN.md T1 and T2): while a DiskFull object exists,
// Windows' WriteFile fails with ERROR_DISK_FULL for files whose path contains `part`, after `bytes` bytes.
// It replaces the address of WriteFile in the import table of every loaded program file (the test, DuckDB,
// Qt, the C runtime), so the code under test runs unchanged. It does not cover memory-mapped files.

#include <windows.h>

#include <psapi.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>

namespace eda::test {

class DiskFull {
public:
    DiskFull(std::wstring part, std::int64_t bytes) {
        static const bool installed = install();
        (void)installed;
        part_ = std::move(part);
        left_ = bytes;
        refused_ = 0;
        active_ = true;
    }
    ~DiskFull() { active_ = false; }
    DiskFull(const DiskFull&) = delete;
    DiskFull& operator=(const DiskFull&) = delete;
    // Writes that failed; 0 means that the hook never saw the file and the test proves nothing.
    static int refused() { return refused_; }

private:
    using WriteFn = BOOL(WINAPI*)(HANDLE, LPCVOID, DWORD, LPDWORD, LPOVERLAPPED);

    static BOOL WINAPI hooked(HANDLE file, LPCVOID data, DWORD n, LPDWORD written, LPOVERLAPPED overlapped) {
        if (active_ && GetFileType(file) == FILE_TYPE_DISK) {
            wchar_t path[2048]{};
            const DWORD len = GetFinalPathNameByHandleW(file, path, 2047, FILE_NAME_NORMALIZED);
            if (len > 0 && len < 2047 && std::wstring(path).find(part_) != std::wstring::npos && (left_ -= n) < 0) {
                ++refused_;
                if (written) *written = 0;
                SetLastError(ERROR_DISK_FULL);
                return FALSE;
            }
        }
        return original_(file, data, n, written, overlapped);
    }

    static bool install() {
        original_ = reinterpret_cast<WriteFn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "WriteFile")));
        HMODULE modules[1024];
        DWORD needed = 0;
        if (!EnumProcessModules(GetCurrentProcess(), modules, sizeof modules, &needed)) return false;
        for (DWORD i = 0; i < needed / sizeof(HMODULE) && i < 1024; ++i) {
            wchar_t name[MAX_PATH]{};
            GetModuleBaseNameW(GetCurrentProcess(), modules[i], name, MAX_PATH);
            // WriteFile itself is in these
            if (_wcsicmp(name, L"kernel32.dll") == 0 || _wcsicmp(name, L"kernelbase.dll") == 0 || _wcsicmp(name, L"ntdll.dll") == 0) continue;
            patch(reinterpret_cast<std::uint8_t*>(modules[i]));
        }
        return true;
    }

    static void patch(std::uint8_t* base) {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        if (!dir.VirtualAddress) return;
        for (auto* imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp) {
            if (!imp->OriginalFirstThunk) continue;
            const auto* names = reinterpret_cast<const IMAGE_THUNK_DATA64*>(base + imp->OriginalFirstThunk);
            auto* addresses = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + imp->FirstThunk);
            for (; names->u1.AddressOfData; ++names, ++addresses) {
                if (IMAGE_SNAP_BY_ORDINAL64(names->u1.Ordinal)) continue;
                if (std::strcmp(reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData)->Name, "WriteFile") != 0) continue;
                DWORD old = 0;
                if (!VirtualProtect(&addresses->u1.Function, sizeof(void*), PAGE_READWRITE, &old)) continue;
                addresses->u1.Function = reinterpret_cast<ULONGLONG>(&hooked);
                VirtualProtect(&addresses->u1.Function, sizeof(void*), old, &old);
            }
        }
    }

    static inline WriteFn original_ = nullptr;
    static inline std::wstring part_;
    static inline std::atomic<std::int64_t> left_{0};
    static inline std::atomic<int> refused_{0};
    static inline std::atomic<bool> active_{false};
};

}  // namespace eda::test
