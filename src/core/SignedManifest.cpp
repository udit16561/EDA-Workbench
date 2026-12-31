#include "core/SignedManifest.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

#include "monocypher-ed25519.h"

namespace fs = std::filesystem;

namespace eda::manifest {
namespace {

std::string toHex(const std::uint8_t* p, std::size_t n) {
    static const char* d = "0123456789abcdef";
    std::string s(n * 2, '0');
    for (std::size_t i = 0; i < n; ++i) s[2 * i] = d[p[i] >> 4], s[2 * i + 1] = d[p[i] & 15];
    return s;
}

bool fromHex(const std::string& hex, std::uint8_t* out, std::size_t n) {
    if (hex.size() != 2 * n) return false;
    const auto v = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (std::size_t i = 0; i < n; ++i) {
        const int a = v(hex[2 * i]), b = v(hex[2 * i + 1]);
        if (a < 0 || b < 0) return false;
        out[i] = std::uint8_t(a * 16 + b);
    }
    return true;
}

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ')) s.pop_back();
    std::size_t i = 0;
    while (i < s.size() && s[i] == ' ') ++i;
    return s.substr(i);
}

Result<std::string> readText(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return Status(ErrorCode::NotFound, "cannot read " + file.filename().string());
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

}  // namespace

Result<std::string> sha512File(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return Status(ErrorCode::NotFound, "cannot read " + file.filename().string());
    crypto_sha512_ctx ctx;
    crypto_sha512_init(&ctx);
    std::vector<char> buf(1 << 20);
    while (in) {
        in.read(buf.data(), std::streamsize(buf.size()));
        if (in.gcount() > 0) crypto_sha512_update(&ctx, reinterpret_cast<const std::uint8_t*>(buf.data()), std::size_t(in.gcount()));
    }
    std::uint8_t h[64];
    crypto_sha512_final(&ctx, h);
    return toHex(h, 64);
}

Result<std::string> makeManifest(const fs::path& root) {
    std::error_code ec;
    std::vector<std::string> rel;
    for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const std::u8string u = fs::relative(it->path(), root, ec).generic_u8string();
        std::string r(u.begin(), u.end());
        if (r == kManifestFile || r == kSignatureFile) continue;
        rel.push_back(r);
    }
    if (ec) return Status(ErrorCode::IoError, "cannot list " + root.string() + ": " + ec.message());
    std::sort(rel.begin(), rel.end());
    std::string out = "eda-manifest 1\n";
    for (const auto& r : rel) {
        const fs::path p = root / fs::path(std::u8string(r.begin(), r.end()));
        EDA_ASSIGN_OR_RETURN(std::string h, sha512File(p));
        out += h + " " + std::to_string(fs::file_size(p, ec)) + " " + r + "\n";
    }
    return out;
}

Result<std::vector<Entry>> parseManifest(const std::string& text) {
    std::istringstream in(text);
    std::string line;
    if (!std::getline(in, line) || trim(line) != "eda-manifest 1") return Status(ErrorCode::InvalidArgument, "not a manifest (version line)");
    std::vector<Entry> out;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty()) continue;
        const auto a = line.find(' '), b = a == std::string::npos ? a : line.find(' ', a + 1);
        if (b == std::string::npos) return Status(ErrorCode::InvalidArgument, "a manifest line has no path");
        Entry e;
        e.sha512 = line.substr(0, a);
        std::uint8_t tmp[64];
        if (!fromHex(e.sha512, tmp, 64)) return Status(ErrorCode::InvalidArgument, "a manifest line has no SHA-512");
        try {
            e.size = std::stoull(line.substr(a + 1, b - a - 1));
        } catch (...) {
            return Status(ErrorCode::InvalidArgument, "a manifest line has no size");
        }
        e.path = line.substr(b + 1);
        if (e.path.empty() || e.path.find("..") != std::string::npos || e.path.front() == '/' || e.path.find(':') != std::string::npos)
            return Status(ErrorCode::InvalidArgument, "a manifest path leaves the folder");
        out.push_back(std::move(e));
    }
    return out;
}

bool checkSignature(const std::string& manifestText, const std::string& signatureHex, const PublicKey& key) {
    std::uint8_t sig[64];
    if (!fromHex(trim(signatureHex), sig, 64)) return false;
    return crypto_ed25519_check(sig, key.data(), reinterpret_cast<const std::uint8_t*>(manifestText.data()), manifestText.size()) == 0;
}

std::optional<PublicKey> parsePublicKey(const std::string& hex) {
    PublicKey k{};
    if (!fromHex(trim(hex), k.data(), k.size())) return std::nullopt;
    return k;
}

std::optional<PublicKey> builtInPublicKey() {
#ifdef EDA_RELEASE_PUBKEY
    return parsePublicKey(EDA_RELEASE_PUBKEY);
#else
    return std::nullopt;
#endif
}

FolderCheck checkFolder(const fs::path& root, const std::optional<PublicKey>& key) {
    FolderCheck r;
    std::error_code ec;
    r.hasManifest = fs::exists(root / kManifestFile, ec);
    if (!r.hasManifest) {
        if (key) r.failures.push_back("no signed file list (MANIFEST.eda)");
        return r;
    }
    auto text = readText(root / kManifestFile);
    if (!text) {
        r.failures.push_back(text.status().message());
        return r;
    }
    if (key) {
        auto sig = readText(root / kSignatureFile);
        if (!sig || !checkSignature(*text, *sig, *key)) {
            r.failures.push_back("the file list's signature does not match this build's release key");
            return r;
        }
        r.signatureChecked = true;
    }
    auto entries = parseManifest(*text);
    if (!entries) {
        r.failures.push_back(entries.status().message());
        return r;
    }
    for (const auto& e : *entries) {
        const fs::path p = root / fs::path(std::u8string(e.path.begin(), e.path.end()));
        if (!fs::is_regular_file(p, ec)) {
            r.failures.push_back("missing: " + e.path);
            continue;
        }
        if (fs::file_size(p, ec) != e.size) {
            r.failures.push_back("changed: " + e.path);
            continue;
        }
        auto h = sha512File(p);
        if (!h || *h != e.sha512) r.failures.push_back("changed: " + e.path);
    }
    return r;
}

}  // namespace eda::manifest
