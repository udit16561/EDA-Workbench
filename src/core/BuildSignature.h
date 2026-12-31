#pragma once

// v1.5 Z8b: is this the owner's build? The exe's own Authenticode signature is checked at start-up (offline: no
// revocation lookup). "Official build · signed by Udit Sharma" when the signature is valid and its signer is the
// owner's certificate (docs/SIGNING.md), otherwise "Unofficial build" (any other signer, or none: development
// builds, forks, builds before the owner has a certificate).

#include <filesystem>
#include <string>

namespace eda {

inline constexpr const char* kOfficialSigner = "Udit Sharma";

struct BuildSignature {
    bool valid = false;   // a valid Authenticode signature (chain to a trusted root, time stamp)
    std::string signer;   // the signing certificate's subject name ("" when unsigned)
    bool official() const;
    std::string label() const;  // "Official build · signed by Udit Sharma" / "Unofficial build"
};

BuildSignature checkSignature(const std::filesystem::path& file);
BuildSignature checkOwnSignature();  // this process's exe, checked once and cached (main() calls it before the window)

}  // namespace eda
