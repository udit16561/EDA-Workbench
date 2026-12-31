#pragma once

// v1.5 Z8b: tamper checks for release folders (the app folder and the AI pack). A release folder carries
// MANIFEST.eda: "eda-manifest 1", then one line per file "<sha512 hex> <size> <path relative to the folder>",
// and MANIFEST.eda.sig: the Ed25519 signature (128 hex digits) of the manifest's exact bytes, made with the
// owner's release key (scripts/make_signing_key.ps1, tools/eda_sign). The public key is built in
// (EDA_RELEASE_PUBKEY, from release/signing_public_key.txt); without one, builds are "unofficial" and only the
// hashes are checked. Files the folder gains later (Python's caches) are not listed and not checked.
// Monocypher 4.0.2 (BSD-2-Clause or CC0, third_party/monocypher-4.0.2) does the hashing and the signatures.

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "core/Status.h"

namespace eda::manifest {

inline constexpr const char* kManifestFile = "MANIFEST.eda";
inline constexpr const char* kSignatureFile = "MANIFEST.eda.sig";

using PublicKey = std::array<std::uint8_t, 32>;

struct Entry {
    std::string path;  // relative, '/' separated, UTF-8
    std::uint64_t size = 0;
    std::string sha512;  // lower-case hex
};

Result<std::string> sha512File(const std::filesystem::path& file);
// Every file under root (sorted, '/' paths) except the manifest and its signature.
Result<std::string> makeManifest(const std::filesystem::path& root);
Result<std::vector<Entry>> parseManifest(const std::string& text);
bool checkSignature(const std::string& manifestText, const std::string& signatureHex, const PublicKey& key);
std::optional<PublicKey> parsePublicKey(const std::string& hex);
// The key built into this build (none in development builds and until the owner made one).
std::optional<PublicKey> builtInPublicKey();

struct FolderCheck {
    bool hasManifest = false;
    bool signatureChecked = false;  // a key was given and the signature matched
    std::vector<std::string> failures;  // "missing: x", "changed: y", "signature does not match", ...
    bool ok() const { return failures.empty(); }
};
// key: the public key to check the signature with; nullopt = hashes only. With a key, a folder without a valid
// signature fails; without one, a folder without a manifest passes (a development folder).
FolderCheck checkFolder(const std::filesystem::path& root, const std::optional<PublicKey>& key);

}  // namespace eda::manifest
