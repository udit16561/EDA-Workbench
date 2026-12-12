#include "core/DllImports.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <set>

#ifdef _WIN32
#include <windows.h>
#endif

namespace eda {
namespace fs = std::filesystem;

namespace {

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

std::string u8(const fs::path& p) {
    const auto s = p.generic_u8string();
    return {s.begin(), s.end()};
}

// Every read is checked against the file size: damaged files end as "unreadable", never out of bounds.
class PeFile {
public:
    struct Import {
        std::string dll;
        std::vector<std::string> functions;  // by name; imports by number are not checked
        bool delayed = false;
    };

    bool load(const fs::path& path) {
        std::ifstream f(path, std::ios::binary);
        if (!f) return false;
        data_.assign(std::istreambuf_iterator<char>(f), {});
        std::uint32_t pe = 0, sig = 0;
        std::uint16_t mz = 0, sections = 0, optSize = 0, magic = 0;
        if (!at(0, mz) || mz != 0x5A4D || !at(0x3C, pe) || !at(pe, sig) || sig != 0x4550) return false;
        if (!at(std::uint64_t(pe) + 4, machine_) || !at(std::uint64_t(pe) + 6, sections) || !at(std::uint64_t(pe) + 20, optSize)) return false;
        const std::uint64_t opt = std::uint64_t(pe) + 24;
        if (!at(opt, magic)) return false;
        if (machine_ != 0x8664 || magic != 0x20B) return true;  // not 64-bit: nothing to check
        x64_ = true;
        if (!at(opt + 108, dirCount_)) return false;
        dirs_ = opt + 112;
        for (std::uint16_t i = 0; i < sections; ++i) {
            const std::uint64_t h = opt + optSize + 40ull * i;
            Section s;
            if (!at(h + 8, s.vsize) || !at(h + 12, s.vaddr) || !at(h + 16, s.rsize) || !at(h + 20, s.raw)) return false;
            sections_.push_back(s);
        }
        return true;
    }

    bool x64() const { return x64_; }

    bool imports(std::vector<Import>& out) const {
        std::uint32_t rva = 0;
        if (directory(1, rva) && rva) {
            for (std::uint32_t i = 0;; ++i) {
                std::uint32_t lookup = 0, name = 0, iat = 0;
                const std::uint64_t d = std::uint64_t(rva) + 20ull * i;
                if (i > kMaxItems || !atRva(d, lookup) || !atRva(d + 12, name) || !atRva(d + 16, iat)) return false;
                if (!name && !iat) break;
                if (!add(name, lookup ? lookup : iat, false, out)) return false;
            }
        }
        if (directory(13, rva) && rva) {
            for (std::uint32_t i = 0;; ++i) {
                std::uint32_t attributes = 0, name = 0, names = 0;
                const std::uint64_t d = std::uint64_t(rva) + 32ull * i;
                if (i > kMaxItems || !atRva(d, attributes) || !atRva(d + 4, name) || !atRva(d + 16, names)) return false;
                if (!name) break;
                if ((attributes & 1) == 0) continue;  // pre-2000 format with absolute addresses: not used in 64-bit files
                if (!add(name, names, true, out)) return false;
            }
        }
        return true;
    }

    std::optional<std::set<std::string>> exports() const {
        std::set<std::string> out;
        std::uint32_t rva = 0, count = 0, names = 0;
        if (!directory(0, rva) || !rva) return out;
        if (!atRva(std::uint64_t(rva) + 24, count) || !atRva(std::uint64_t(rva) + 32, names) || count > kMaxItems) return std::nullopt;
        for (std::uint32_t i = 0; i < count; ++i) {
            std::uint32_t n = 0;
            std::string s;
            if (!atRva(std::uint64_t(names) + 4ull * i, n) || !text(n, s)) return std::nullopt;
            out.insert(std::move(s));
        }
        return out;
    }

private:
    static constexpr std::uint32_t kMaxItems = 1u << 20;
    struct Section { std::uint32_t vaddr = 0, vsize = 0, raw = 0, rsize = 0; };

    template <class T>
    bool at(std::uint64_t pos, T& v) const {
        if (pos > data_.size() || data_.size() - pos < sizeof(T)) return false;
        std::memcpy(&v, data_.data() + pos, sizeof(T));
        return true;
    }
    std::optional<std::uint64_t> offset(std::uint64_t rva) const {
        for (const auto& s : sections_)
            if (rva >= s.vaddr && rva - s.vaddr < s.rsize) return s.raw + (rva - s.vaddr);
        return std::nullopt;
    }
    template <class T>
    bool atRva(std::uint64_t rva, T& v) const {
        const auto o = offset(rva);
        return o && at(*o, v);
    }
    bool directory(std::uint32_t index, std::uint32_t& rva) const {
        rva = 0;
        return index < dirCount_ && at(dirs_ + 8ull * index, rva);
    }
    bool text(std::uint64_t rva, std::string& out) const {
        const auto o = offset(rva);
        if (!o) return false;
        for (std::uint64_t i = *o; i < data_.size() && i - *o < 8192; ++i) {
            if (data_[i] == '\0') {
                out.assign(data_, *o, i - *o);
                return true;
            }
        }
        return false;
    }
    bool add(std::uint32_t name, std::uint32_t table, bool delayed, std::vector<Import>& out) const {
        Import imp;
        imp.delayed = delayed;
        if (!text(name, imp.dll)) return false;
        for (std::uint32_t i = 0;; ++i) {
            std::uint64_t entry = 0;
            if (i > kMaxItems || !atRva(std::uint64_t(table) + 8ull * i, entry)) return false;
            if (!entry) break;
            if (entry >> 63) continue;  // imported by number
            std::string fn;
            if (!text((entry & 0x7FFFFFFF) + 2, fn)) return false;
            imp.functions.push_back(std::move(fn));
        }
        out.push_back(std::move(imp));
        return true;
    }

    std::string data_;
    std::vector<Section> sections_;
    std::uint16_t machine_ = 0;
    std::uint64_t dirs_ = 0;
    std::uint32_t dirCount_ = 0;
    bool x64_ = false;
};

// A DLL of Windows: System32 or an API set such as api-ms-win-crt-runtime-l1-1-0.dll.
class SystemDll {
public:
    explicit SystemDll(const std::string& name) {
#ifdef _WIN32
        module_ = LoadLibraryExA(name.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
#else
        (void)name;
#endif
    }
    ~SystemDll() {
#ifdef _WIN32
        if (module_) FreeLibrary(module_);
#endif
    }
    SystemDll(const SystemDll&) = delete;
    SystemDll& operator=(const SystemDll&) = delete;
#ifdef _WIN32
    bool found() const { return module_ != nullptr; }
    bool has(const std::string& fn) const { return GetProcAddress(module_, fn.c_str()) != nullptr; }

private:
    HMODULE module_ = nullptr;
#else
    bool found() const { return false; }
    bool has(const std::string&) const { return false; }
#endif
};

bool isProgramFile(const fs::path& p) {
    const std::string ext = lower(u8(p.extension()));
    return ext == ".exe" || ext == ".dll" || ext == ".pyd";
}

}  // namespace

std::string MissingImport::text() const {
    return file + " needs " + dll + (function.empty() ? std::string(", which was not found") : ", which has no function " + function) +
           (optional ? " (only if that part is used)" : "");
}

bool ImportScan::ok() const {
    return files > 0 && unreadable.empty() && std::all_of(missing.begin(), missing.end(), [](const MissingImport& m) { return m.optional; });
}

std::vector<fs::path> foldersWithDlls(const fs::path& root) {
    std::set<fs::path> dirs;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
        if (lower(u8(it->path().extension())) == ".dll") dirs.insert(it->path().parent_path());
    return {dirs.begin(), dirs.end()};
}

ImportScan scanImports(const fs::path& root, const std::vector<fs::path>& extraDirs, const std::vector<fs::path>& skip) {
    ImportScan scan;
    std::error_code ec;
    std::vector<fs::path> files;
    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
    for (const fs::recursive_directory_iterator end; !ec && it != end; it.increment(ec)) {
        if (std::find(skip.begin(), skip.end(), it->path()) != skip.end()) {
            it.disable_recursion_pending();
            continue;
        }
        std::error_code fileEc;
        if (it->is_regular_file(fileEc) && isProgramFile(it->path())) files.push_back(it->path());
    }
    if (ec) scan.unreadable.push_back(u8(root) + ": " + ec.message());
    std::sort(files.begin(), files.end());

    std::map<fs::path, std::optional<std::set<std::string>>> exports;  // local DLLs; nullopt = unreadable
    const auto exportsOf = [&](const fs::path& dll) -> const std::optional<std::set<std::string>>& {
        auto found = exports.find(dll);
        if (found == exports.end()) {
            PeFile pe;
            found = exports.emplace(dll, pe.load(dll) && pe.x64() ? pe.exports() : std::nullopt).first;
        }
        return found->second;
    };

    for (const auto& file : files) {
        const std::string shown = u8(file.lexically_relative(root));
        PeFile pe;
        std::vector<PeFile::Import> imports;
        if (!pe.load(file)) {
            scan.unreadable.push_back(shown);
            continue;
        }
        if (!pe.x64()) continue;
        ++scan.files;
        if (!pe.imports(imports)) {
            scan.unreadable.push_back(shown);
            continue;
        }
        for (const auto& imp : imports) {
            ++scan.imports;
            const auto missing = [&](const std::string& fn) { scan.missing.push_back({shown, imp.dll, fn, imp.delayed}); };
            if (lower(imp.dll) == lower(u8(file.filename()))) continue;
            fs::path local;
            std::vector<fs::path> dirs{file.parent_path()};
            dirs.insert(dirs.end(), extraDirs.begin(), extraDirs.end());
            for (const auto& d : dirs) {
                std::error_code fileEc;
                if (fs::is_regular_file(d / imp.dll, fileEc)) {
                    local = d / imp.dll;
                    break;
                }
            }
            if (!local.empty()) {
                const auto& names = exportsOf(local);
                if (!names) {
                    scan.missing.push_back({shown, imp.dll + " (damaged or not 64-bit)", "", imp.delayed});
                    continue;
                }
                for (const auto& fn : imp.functions)
                    if (!names->count(fn)) missing(fn);
                continue;
            }
            const SystemDll dll(imp.dll);
            if (!dll.found()) {
                missing("");
                continue;
            }
            for (const auto& fn : imp.functions)
                if (!dll.has(fn)) missing(fn);
        }
    }
    return scan;
}

}  // namespace eda
