#include "assistant/Install.h"
#include "core/SafeText.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>

#include "assistant/LlamaServer.h"
#include "miniz.h"

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>
#endif

namespace fs = std::filesystem;

namespace eda::assistant {

std::vector<DownloadFile> assistantDownloads() {
    const std::string llama = std::string("llama.cpp-") + kLlamaBuild;
    const fs::path model = fs::path("models") / "Qwen__Qwen3-4B-GGUF" / kModelRevision;
    const std::string hf = std::string("https://huggingface.co/") + kModelRepo + "/resolve/" + kModelRevision + "/";
    // SHA-256: GitHub release asset digest (install_dependencies.ps1) and models.lock.json.
    return {
        {std::string("https://github.com/ggml-org/llama.cpp/releases/download/") + kLlamaBuild + "/llama-" + kLlamaBuild +
             "-bin-win-cpu-x64.zip",
         fs::path("downloads") / ("llama-" + std::string(kLlamaBuild) + "-bin-win-cpu-x64.zip"),
         "0867c46f4116084cb6e25c0951c6330a8cd860c54b4fd7da0353649875d59a65", 25098940ull, llama},
        {std::string("https://raw.githubusercontent.com/ggml-org/llama.cpp/") + kLlamaBuild + "/LICENSE",
         fs::path(llama) / "LICENSE-llama.cpp.txt", "94f29bbed6a22c35b992c5c6ebf0e7c92f13b836b90f36f461c9cf2f0f1d010d", 1078ull, {}},
        {hf + "LICENSE", model / "LICENSE", "5de36594c10839788a8c589443a8ef9d8b8d17c65a1b5807206ae037fc36c6bd", 11544ull, {}},
        {hf + kModelFile, model / kModelFile, "7485fe6f11af29433bc51cab58009521f205840f5b4ae3a32fa7f92e8534fdf5", kModelBytes, {}},
    };
}

std::uint64_t totalBytes(const std::vector<DownloadFile>& files) {
    std::uint64_t n = 0;
    for (const auto& f : files) n += f.bytes;
    return n;
}

#ifdef _WIN32
Result<std::string> sha256OfFile(const fs::path& file, const CancellationToken* token) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return Status(ErrorCode::IoError, "cannot read " + file.generic_string());
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0)
        return Status(ErrorCode::Internal, "SHA-256 is not available");
    Status st;
    if (BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) != 0) st = Status(ErrorCode::Internal, "SHA-256 is not available");
    std::vector<char> buf(1 << 20);
    while (st.isOk() && in) {
        if (token && token->isCancelled()) { st = Status::cancelled(); break; }
        in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        if (in.gcount() > 0) BCryptHashData(hash, reinterpret_cast<PUCHAR>(buf.data()), static_cast<ULONG>(in.gcount()), 0);
    }
    unsigned char digest[32] = {};
    if (st.isOk()) BCryptFinishHash(hash, digest, sizeof(digest), 0);
    if (hash) BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(alg, 0);
    if (!st.isOk()) return st;
    static const char* hex = "0123456789abcdef";
    std::string out;
    for (unsigned char b : digest) {
        out += hex[b >> 4];
        out += hex[b & 15];
    }
    return out;
}

namespace {

std::wstring widen(const std::string& s) { return fs::path(s).wstring(); }

struct HttpHandle {
    HINTERNET h = nullptr;
    ~HttpHandle() { if (h) WinHttpCloseHandle(h); }
};

// HTTPS_PROXY / https_proxy ("http://host:port/") → "host:port"; empty when unset.
std::wstring envProxy() {
    for (const char* name : {"HTTPS_PROXY", "https_proxy"}) {
        char* v = nullptr;
        size_t n = 0;
        if (_dupenv_s(&v, &n, name) == 0 && v) {
            std::string s = v;
            free(v);
            if (const auto p = s.find("://"); p != std::string::npos) s = s.substr(p + 3);
            if (const auto at = s.rfind('@'); at != std::string::npos) s = s.substr(at + 1);  // never send credentials
            while (!s.empty() && s.back() == '/') s.pop_back();
            if (!s.empty()) return widen(s);
        }
    }
    return {};
}

std::string lastError(const char* what) { return std::string(what) + " failed (error " + std::to_string(GetLastError()) + ")"; }

}  // namespace

Status httpFetch(const std::string& url, const fs::path& dest, std::uint64_t expectedBytes, const DownloadProgress& progress,
                 const CancellationToken* token) {
    const std::wstring wurl = widen(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {}, path[2048] = {};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTPS)
        return Status(ErrorCode::InvalidArgument, "only https downloads are allowed: " + url);

    const std::wstring proxy = envProxy();
    HttpHandle session{WinHttpOpen(L"EDAWorkbench-setup", proxy.empty() ? WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY : WINHTTP_ACCESS_TYPE_NAMED_PROXY,
                                   proxy.empty() ? WINHTTP_NO_PROXY_NAME : proxy.c_str(), WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.h) return Status(ErrorCode::IoError, lastError("WinHttpOpen"));
    HttpHandle connect{WinHttpConnect(session.h, host, uc.nPort, 0)};
    if (!connect.h) return Status(ErrorCode::IoError, lastError("WinHttpConnect"));
    HttpHandle request{WinHttpOpenRequest(connect.h, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                          WINHTTP_FLAG_SECURE)};
    if (!request.h) return Status(ErrorCode::IoError, lastError("WinHttpOpenRequest"));
    WinHttpSetTimeouts(request.h, 15000, 15000, 30000, 60000);

    std::error_code ec;
    std::uint64_t have = fs::exists(dest, ec) ? fs::file_size(dest, ec) : 0;
    if (expectedBytes && have >= expectedBytes) return Status::ok();
    const std::wstring range = have ? L"Range: bytes=" + std::to_wstring(have) + L"-" : std::wstring();
    if (!WinHttpSendRequest(request.h, range.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : range.c_str(), static_cast<DWORD>(-1L),
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr))
        return Status(ErrorCode::IoError, lastError(("Connecting to " + std::string(url.substr(0, url.find('/', 8)))).c_str()) +
                                              ". Check the network or proxy settings and try again: the download continues where it stopped.");
    DWORD code = 0, size = sizeof(code);
    WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &size,
                        WINHTTP_NO_HEADER_INDEX);
    if (code == 416 && expectedBytes && have == expectedBytes) return Status::ok();
    if (code != 200 && code != 206) return Status(ErrorCode::IoError, "HTTP " + std::to_string(code) + " from " + url + " (a proxy may have answered). Check the network or proxy settings and try again: the download continues where it stopped.");
    if (code == 200) have = 0;  // the server ignored the range: start over

    fs::create_directories(dest.parent_path(), ec);
    std::ofstream out(dest, std::ios::binary | (have ? std::ios::app : std::ios::trunc));
    if (!out) return Status(ErrorCode::IoError, "cannot write " + dest.generic_string());
    std::vector<char> buf(1 << 16);
    for (;;) {
        if (token && token->isCancelled()) return Status::cancelled();
        DWORD got = 0;
        if (!WinHttpReadData(request.h, buf.data(), static_cast<DWORD>(buf.size()), &got))
            return Status(ErrorCode::IoError, lastError("Download") + ". Check the network or proxy settings and try again: the download continues where it stopped.");
        if (got == 0) break;
        out.write(buf.data(), got);
        if (!out) return Status(ErrorCode::IoError, "cannot write " + dest.generic_string() + " (disk full?)");
        have += got;
        if (progress) progress(have, expectedBytes);
    }
    return Status::ok();
}

namespace {

std::size_t writeToFile(void* opaque, mz_uint64, const void* data, std::size_t n) {
    return std::fwrite(data, 1, n, static_cast<FILE*>(opaque));
}

// Folders and file names separated by /: no backslash, drive, "..", device name or hidden stream.
bool safeEntryName(std::string_view name) {
    if (!name.empty() && name.back() == '/') name.remove_suffix(1);  // a folder
    for (;;) {
        const auto slash = name.find('/');
        if (!isSafeFileName(name.substr(0, slash))) return false;
        if (slash == std::string_view::npos) return true;
        name.remove_prefix(slash + 1);
    }
}

// Extracts every file of `zip` into `dir` (flat or nested). With one unsafe name nothing is extracted.
Status unzip(const fs::path& zip, const fs::path& dir, const CancellationToken* token) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, zip.c_str(), L"rb") != 0 || !f) return Status(ErrorCode::IoError, "cannot open " + zip.generic_string());
    mz_zip_archive a{};
    std::error_code ec;
    const auto bytes = fs::file_size(zip, ec);
    Status st;
    if (!mz_zip_reader_init_cfile(&a, f, bytes, 0)) st = Status(ErrorCode::IoError, "not a zip file: " + zip.generic_string());
    for (mz_uint i = 0; st.isOk() && i < mz_zip_reader_get_num_files(&a); ++i) {  // every name before the first file
        mz_zip_archive_file_stat s{};
        if (!mz_zip_reader_file_stat(&a, i, &s)) st = Status(ErrorCode::IoError, "damaged zip: " + zip.generic_string());
        else if (!safeEntryName(s.m_filename)) st = Status(ErrorCode::InvalidArgument, std::string("unsafe path in zip: ") + s.m_filename);
    }
    for (mz_uint i = 0; st.isOk() && i < mz_zip_reader_get_num_files(&a); ++i) {
        if (token && token->isCancelled()) { st = Status::cancelled(); break; }
        mz_zip_archive_file_stat s{};
        if (!mz_zip_reader_file_stat(&a, i, &s)) { st = Status(ErrorCode::IoError, "damaged zip: " + zip.generic_string()); break; }
        const std::string name = s.m_filename;
        const fs::path out = dir / fs::path(std::u8string(name.begin(), name.end()));
        if (mz_zip_reader_is_file_a_directory(&a, i)) { fs::create_directories(out, ec); continue; }
        fs::create_directories(out.parent_path(), ec);
        FILE* o = nullptr;
        if (_wfopen_s(&o, out.c_str(), L"wb") != 0 || !o) { st = Status(ErrorCode::IoError, "cannot write " + out.generic_string()); break; }
        const bool ok = mz_zip_reader_extract_to_callback(&a, i, writeToFile, o, 0);
        std::fclose(o);
        if (!ok) st = Status(ErrorCode::IoError, std::string("cannot extract ") + s.m_filename);
    }
    mz_zip_reader_end(&a);
    std::fclose(f);
    return st;
}

}  // namespace

Status installAssistant(const fs::path& root, const std::vector<DownloadFile>& files, const Fetcher& fetch,
                        const DownloadProgress& progress, const CancellationToken* token) {
    const std::uint64_t total = totalBytes(files);
    std::uint64_t before = 0;
    std::error_code ec;
    for (const auto& file : files) {
        const fs::path dest = root / file.relPath;
        const bool done = !file.unzipTo.empty() ? fs::exists(root / file.unzipTo, ec)
                                                : fs::exists(dest, ec) && fs::file_size(dest, ec) == file.bytes;
        if (!done) {
            const fs::path part = dest.parent_path() / (dest.filename().wstring() + L".part");
            fs::create_directories(dest.parent_path(), ec);
            auto report = [&](std::uint64_t got, std::uint64_t) { if (progress) progress(before + got, total); };
            EDA_RETURN_IF_ERROR(fetch(file.url, part, file.bytes, report, token));
            const auto got = fs::file_size(part, ec);
            if (ec || got != file.bytes) {
                if (!ec && got > file.bytes) fs::remove(part, ec);
                return Status(ErrorCode::IoError, "download of " + dest.filename().string() + " is incomplete (" + std::to_string(got) +
                                                      " of " + std::to_string(file.bytes) + " bytes); try again to resume.");
            }
            EDA_ASSIGN_OR_RETURN(std::string sha, sha256OfFile(part, token));
            if (sha != file.sha256) {
                fs::remove(part, ec);
                return Status(ErrorCode::IoError, dest.filename().string() + " failed the SHA-256 check (got " + sha + "); it was deleted.");
            }
            fs::rename(part, dest, ec);
            if (ec) return Status(ErrorCode::IoError, "cannot move " + dest.generic_string() + ": " + ec.message());
            if (!file.unzipTo.empty()) {
                const fs::path target = root / file.unzipTo;
                const fs::path tmp = target.parent_path() / (target.filename().wstring() + L".tmp");
                fs::remove_all(tmp, ec);
                EDA_RETURN_IF_ERROR(unzip(dest, tmp, token));
                fs::rename(tmp, target, ec);
                if (ec) return Status(ErrorCode::IoError, "cannot move " + target.generic_string() + ": " + ec.message());
                fs::remove(dest, ec);
            }
        }
        before += file.bytes;
        if (progress) progress(before, total);
    }
    return Status::ok();
}
#endif

}  // namespace eda::assistant
