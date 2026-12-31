// v1.5 Z8b: the release signing tool (no Qt). The owner makes the key pair once and signs each release's file lists:
//
//   eda_sign keygen  <private key file> <public key file>   asks for a passphrase twice (typed, never shown)
//   eda_sign manifest <folder>                              writes <folder>/MANIFEST.eda
//   eda_sign sign    <private key file> <folder>            asks for the passphrase; writes MANIFEST.eda.sig
//   eda_sign verify  <public key file> <folder>             exit 0 when the signature and every file match
//
// The private key file holds the 32-byte Ed25519 seed encrypted with XChaCha20-Poly1305 under a key derived from
// the passphrase by Argon2id (64 MiB, 3 passes). The passphrase is read from the console with echo off (or one
// line of standard input when it is not a console), is never an argument or an environment variable, and is wiped
// from memory after use. Monocypher 4.0.2 does the cryptography; BCryptGenRandom gives the randomness.
#include <windows.h>
#include <bcrypt.h>

#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "core/SignedManifest.h"
#include "monocypher-ed25519.h"
#include "monocypher.h"

namespace fs = std::filesystem;
using namespace eda;

namespace {

std::string hex(const std::uint8_t* p, std::size_t n) {
    static const char* d = "0123456789abcdef";
    std::string s;
    for (std::size_t i = 0; i < n; ++i) s += d[p[i] >> 4], s += d[p[i] & 15];
    return s;
}

bool unhex(const std::string& h, std::uint8_t* out, std::size_t n) {
    if (h.size() != 2 * n) return false;
    for (std::size_t i = 0; i < n; ++i) {
        unsigned v = 0;
        if (sscanf_s(h.c_str() + 2 * i, "%2x", &v) != 1) return false;
        out[i] = std::uint8_t(v);
    }
    return true;
}

bool randomBytes(std::uint8_t* p, std::size_t n) {
    return BCryptGenRandom(nullptr, p, ULONG(n), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
}

std::string readPassphrase(const char* prompt) {
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    const bool console = GetConsoleMode(in, &mode) != 0;
    std::cerr << prompt << std::flush;
    if (console) SetConsoleMode(in, mode & ~DWORD(ENABLE_ECHO_INPUT));
    std::string line;
    std::getline(std::cin, line);
    if (console) {
        SetConsoleMode(in, mode);
        std::cerr << "\n";
    }
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    return line;
}

void wipe(std::string& s) {
    if (!s.empty()) crypto_wipe(s.data(), s.size());
    s.clear();
}

constexpr std::uint32_t kArgonBlocks = 65536;  // 64 MiB
constexpr std::uint32_t kArgonPasses = 3;

void deriveKey(std::uint8_t key[32], const std::string& pass, const std::uint8_t salt[16]) {
    std::vector<std::uint8_t> work(std::size_t(kArgonBlocks) * 1024);
    const crypto_argon2_config cfg{CRYPTO_ARGON2_ID, kArgonBlocks, kArgonPasses, 1};
    const crypto_argon2_inputs inputs{reinterpret_cast<const std::uint8_t*>(pass.data()), salt, std::uint32_t(pass.size()), 16};
    crypto_argon2(key, 32, work.data(), cfg, inputs, crypto_argon2_no_extras);
    crypto_wipe(work.data(), work.size());
}

int keygen(const fs::path& priv, const fs::path& pub) {
    std::error_code ec;
    if (fs::exists(priv, ec)) {
        std::cerr << "refused: " << priv.string() << " exists (a key is never overwritten)\n";
        return 2;
    }
    std::string p1 = readPassphrase("New passphrase (at least 12 characters): ");
    std::string p2 = readPassphrase("The same passphrase again: ");
    if (p1 != p2 || p1.size() < 12) {
        wipe(p1), wipe(p2);
        std::cerr << "refused: the two passphrases differ or are shorter than 12 characters\n";
        return 2;
    }
    wipe(p2);
    std::uint8_t seed[32], salt[16], nonce[24], key[32], mac[16], cipher[32], sk[64], pk[32];
    if (!randomBytes(seed, 32) || !randomBytes(salt, 16) || !randomBytes(nonce, 24)) {
        std::cerr << "no system randomness\n";
        return 3;
    }
    std::uint8_t seedCopy[32];
    std::copy(seed, seed + 32, seedCopy);
    crypto_ed25519_key_pair(sk, pk, seedCopy);  // wipes seedCopy
    deriveKey(key, p1, salt);
    wipe(p1);
    crypto_aead_lock(cipher, mac, key, nonce, nullptr, 0, seed, 32);
    crypto_wipe(key, 32), crypto_wipe(seed, 32), crypto_wipe(sk, 64);
    fs::create_directories(priv.parent_path(), ec);
    {
        std::ofstream f(priv, std::ios::binary);
        f << "eda-signing-key 1\n" << hex(salt, 16) << " " << hex(nonce, 24) << " " << hex(mac, 16) << " " << hex(cipher, 32) << "\n";
        if (!f) {
            std::cerr << "cannot write " << priv.string() << "\n";
            return 3;
        }
    }
    std::ofstream(pub, std::ios::binary) << hex(pk, 32) << "\n";
    std::cout << "public key " << hex(pk, 32) << "\n";
    return 0;
}

int loadSecret(const fs::path& priv, std::uint8_t sk[64]) {
    std::ifstream f(priv, std::ios::binary);
    std::string head, s, n, m, c;
    if (!(f >> head >> s) || head != "eda-signing-key" || s != "1" || !(f >> s >> n >> m >> c)) {
        std::cerr << "not a signing key file: " << priv.string() << "\n";
        return 2;
    }
    std::uint8_t salt[16], nonce[24], mac[16], cipher[32], key[32], seed[32], pk[32];
    if (!unhex(s, salt, 16) || !unhex(n, nonce, 24) || !unhex(m, mac, 16) || !unhex(c, cipher, 32)) {
        std::cerr << "damaged signing key file\n";
        return 2;
    }
    std::string pass = readPassphrase("Passphrase: ");
    deriveKey(key, pass, salt);
    wipe(pass);
    const int bad = crypto_aead_unlock(seed, mac, key, nonce, nullptr, 0, cipher, 32);
    crypto_wipe(key, 32);
    if (bad) {
        std::cerr << "wrong passphrase\n";
        return 4;
    }
    crypto_ed25519_key_pair(sk, pk, seed);  // wipes seed
    return 0;
}

int sign(const fs::path& priv, const fs::path& folder) {
    std::ifstream f(folder / manifest::kManifestFile, std::ios::binary);
    if (!f) {
        std::cerr << "no " << manifest::kManifestFile << " in " << folder.string() << " (run eda_sign manifest first)\n";
        return 2;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    const std::string text = ss.str();
    std::uint8_t sk[64], sig[64];
    if (const int rc = loadSecret(priv, sk)) return rc;
    crypto_ed25519_sign(sig, sk, reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
    crypto_wipe(sk, 64);
    std::ofstream(folder / manifest::kSignatureFile, std::ios::binary) << hex(sig, 64) << "\n";
    std::cout << "signed " << (folder / manifest::kManifestFile).string() << "\n";
    return 0;
}

int verify(const fs::path& pubFile, const fs::path& folder) {
    std::ifstream f(pubFile);
    std::string h;
    f >> h;
    const auto key = manifest::parsePublicKey(h);
    if (!key) {
        std::cerr << "not a public key file: " << pubFile.string() << "\n";
        return 2;
    }
    const auto r = manifest::checkFolder(folder, key);
    for (const auto& x : r.failures) std::cout << "FAIL " << x << "\n";
    std::cout << (r.ok() ? "OK signature and every file match\n" : "FAILED\n");
    return r.ok() ? 0 : 1;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    const auto usage = [] {
        std::cerr << "usage: eda_sign keygen <private key file> <public key file> | manifest <folder> | sign <private key file> <folder> | "
                     "verify <public key file> <folder>\n";
        return 64;
    };
    if (argc < 3) return usage();
    const std::wstring cmd = argv[1];
    if (cmd == L"keygen" && argc == 4) return keygen(argv[2], argv[3]);
    if (cmd == L"manifest" && argc == 3) {
        auto m = manifest::makeManifest(argv[2]);
        if (!m) {
            std::cerr << m.status().message() << "\n";
            return 3;
        }
        std::ofstream(fs::path(argv[2]) / manifest::kManifestFile, std::ios::binary) << *m;
        std::cout << "wrote " << (fs::path(argv[2]) / manifest::kManifestFile).string() << "\n";
        return 0;
    }
    if (cmd == L"sign" && argc == 4) return sign(argv[2], argv[3]);
    if (cmd == L"verify" && argc == 4) return verify(argv[2], argv[3]);
    return usage();
}
