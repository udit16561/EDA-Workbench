#pragma once
// Opt-in download of the local assistant (v1.0 item 5c, docs/AI_FEATURES.md §6.2 and §7): the pinned
// llama.cpp CPU build and the pinned Qwen3-4B Q4_K_M GGUF, into a folder laid out like the tools
// root, so defaultAssistantConfig(root) finds them. Runs only when the user asks for it (Help >
// Install local assistant…). Every file is size- and SHA-256-checked before it is moved into
// place; an interrupted download resumes from its `.part` file. Qt-free (WinHTTP, miniz).

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "core/CancellationToken.h"
#include "core/Status.h"

namespace eda::assistant {

struct DownloadFile {
    std::string url;
    std::filesystem::path relPath;  // under the install root
    std::string sha256;             // lower-case hex
    std::uint64_t bytes = 0;
    std::filesystem::path unzipTo;  // non-empty: a zip, extracted to this folder (under the root), then deleted
};

// The pinned files (llama.cpp kLlamaBuild zip + licence, model + licence).
std::vector<DownloadFile> assistantDownloads();
std::uint64_t totalBytes(const std::vector<DownloadFile>& files);

// Bytes received so far and the total.
using DownloadProgress = std::function<void(std::uint64_t done, std::uint64_t total)>;
// Fetches `url` and appends to `dest` from its current size (HTTP Range). Must leave `dest` holding
// whatever arrived, so a later call can resume.
using Fetcher = std::function<Status(const std::string& url, const std::filesystem::path& dest, std::uint64_t expectedBytes,
                                     const DownloadProgress& progress, const CancellationToken* token)>;

// WinHTTP fetcher: the system proxy (or HTTPS_PROXY when set), redirects followed, TLS only.
Status httpFetch(const std::string& url, const std::filesystem::path& dest, std::uint64_t expectedBytes,
                 const DownloadProgress& progress, const CancellationToken* token);

// Overall progress: bytes of all files, done and total.
Status installAssistant(const std::filesystem::path& root, const std::vector<DownloadFile>& files, const Fetcher& fetch,
                        const DownloadProgress& progress, const CancellationToken* token);

// Lower-case hex SHA-256 of a file (bcrypt).
Result<std::string> sha256OfFile(const std::filesystem::path& file, const CancellationToken* token);

}  // namespace eda::assistant
