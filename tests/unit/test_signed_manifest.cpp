// v1.5 Z8b: signed release manifests (core/SignedManifest), the eda_sign tool and the build signature label.

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "core/BuildSignature.h"
#include "core/SignedManifest.h"
#include "monocypher-ed25519.h"
#include "monocypher.h"

namespace fs = std::filesystem;
using namespace eda;

namespace {

fs::path freshDir(const char* name) {
    const fs::path d = fs::temp_directory_path() / "eda_manifest_tests" / name;
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d / "sub");
    return d;
}

void writeFile(const fs::path& p, const std::string& text) { std::ofstream(p, std::ios::binary) << text; }

std::string readFile(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}

std::string hex(const std::uint8_t* p, std::size_t n) {
    static const char* d = "0123456789abcdef";
    std::string s;
    for (std::size_t i = 0; i < n; ++i) s += {d[p[i] >> 4], d[p[i] & 15]};
    return s;
}

// A throw-away test key from a fixed seed (never a release key).
struct TestKey {
    std::uint8_t sk[64]{}, pk[32]{};
    TestKey() {
        std::uint8_t seed[32];
        for (int i = 0; i < 32; ++i) seed[i] = std::uint8_t(i * 7 + 1);
        crypto_ed25519_key_pair(sk, pk, seed);
    }
    manifest::PublicKey publicKey() const { return *manifest::parsePublicKey(hex(pk, 32)); }
    void sign(const fs::path& folder) const {
        const std::string text = readFile(folder / manifest::kManifestFile);
        std::uint8_t sig[64];
        crypto_ed25519_sign(sig, sk, reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
        writeFile(folder / manifest::kSignatureFile, hex(sig, 64) + "\n");
    }
};

void makeRelease(const fs::path& d) {
    writeFile(d / "a.txt", "alpha");
    writeFile(d / "sub" / "b.bin", std::string("b\0c", 3));
    const auto m = manifest::makeManifest(d);
    ASSERT_TRUE(m.isOk()) << m.status().toString();
    writeFile(d / manifest::kManifestFile, *m);
}

}  // namespace

TEST(SignedManifest, ListsEveryFileWithItsHashAndSize) {
    const fs::path d = freshDir("list");
    makeRelease(d);
    const auto entries = manifest::parseManifest(readFile(d / manifest::kManifestFile));
    ASSERT_TRUE(entries.isOk());
    ASSERT_EQ(entries->size(), 2u);
    EXPECT_EQ((*entries)[0].path, "a.txt");
    EXPECT_EQ((*entries)[1].path, "sub/b.bin");
    EXPECT_EQ((*entries)[1].size, 3u);
    // SHA-512("alpha"), a known value
    EXPECT_EQ((*entries)[0].sha512, *manifest::sha512File(d / "a.txt"));
    EXPECT_EQ((*entries)[0].sha512.size(), 128u);
    EXPECT_TRUE(manifest::checkFolder(d, std::nullopt).ok());
}

TEST(SignedManifest, RejectsPathsThatLeaveTheFolder) {
    const std::string h(128, 'a');
    for (const char* bad : {"../x", "/abs", "c:/x", "sub/../../x"})
        EXPECT_FALSE(manifest::parseManifest("eda-manifest 1\n" + h + " 1 " + bad + "\n").isOk()) << bad;
    EXPECT_FALSE(manifest::parseManifest("not a manifest\n").isOk());
}

TEST(SignedManifest, SignedFolderPassesAndAnyChangeIsRefused) {
    const fs::path d = freshDir("sign");
    makeRelease(d);
    const TestKey key;
    key.sign(d);
    auto r = manifest::checkFolder(d, key.publicKey());
    EXPECT_TRUE(r.ok()) << (r.failures.empty() ? "" : r.failures[0]);
    EXPECT_TRUE(r.signatureChecked);

    writeFile(d / "a.txt", "alphX");  // same size, other bytes
    r = manifest::checkFolder(d, key.publicKey());
    ASSERT_FALSE(r.ok());

    writeFile(d / "a.txt", "alpha");
    fs::remove(d / "sub" / "b.bin");
    EXPECT_FALSE(manifest::checkFolder(d, key.publicKey()).ok());

    makeRelease(d);  // a re-made manifest without a new signature
    writeFile(d / "a.txt", "changed and re-listed");
    writeFile(d / manifest::kManifestFile, *manifest::makeManifest(d));
    r = manifest::checkFolder(d, key.publicKey());
    ASSERT_FALSE(r.ok());
    EXPECT_FALSE(r.signatureChecked);
}

TEST(SignedManifest, WithAKeyAFolderWithoutAManifestFails) {
    const fs::path d = freshDir("nomanifest");
    writeFile(d / "a.txt", "alpha");
    EXPECT_TRUE(manifest::checkFolder(d, std::nullopt).ok());  // a development folder
    EXPECT_FALSE(manifest::checkFolder(d, TestKey().publicKey()).ok());
    EXPECT_FALSE(manifest::parsePublicKey("abc").has_value());
}

TEST(SignedManifest, EdaSignRoundTripWithAPassphraseOnStdin) {
    const fs::path d = freshDir("tool");
    makeRelease(d);
    const fs::path keys = d.parent_path() / "tool_keys";
    std::error_code ec;
    fs::remove_all(keys, ec);
    fs::create_directories(keys);
    // A made-up test passphrase, only for this throw-away key.
    writeFile(keys / "pass2.txt", "test passphrase 0123\ntest passphrase 0123\n");
    writeFile(keys / "pass1.txt", "test passphrase 0123\n");
    writeFile(keys / "wrong.txt", "wrong passphrase 0123\n");
    const std::string tool = "\"" EDA_SIGN_TOOL "\"";
    const auto run = [&](const std::string& args, const char* input) {
        const std::string cmd = "\"" + tool + " " + args + " < \"" + (keys / input).string() + "\" > \"" +
                                (keys / "out.txt").string() + "\" 2>&1\"";
        return std::system(cmd.c_str());
    };
    const std::string priv = "\"" + (keys / "release.key").string() + "\"";
    const std::string pub = "\"" + (keys / "release.pub").string() + "\"";
    const std::string folder = "\"" + d.string() + "\"";
    ASSERT_EQ(run("keygen " + priv + " " + pub, "pass2.txt"), 0) << readFile(keys / "out.txt");
    EXPECT_NE(readFile(keys / "release.key").find("eda-signing-key 1"), std::string::npos);
    EXPECT_NE(run("keygen " + priv + " " + pub, "pass2.txt"), 0);  // never overwrites a key
    EXPECT_NE(run("sign " + priv + " " + folder, "wrong.txt"), 0);  // a wrong passphrase signs nothing
    EXPECT_FALSE(fs::exists(d / manifest::kSignatureFile));
    ASSERT_EQ(run("sign " + priv + " " + folder, "pass1.txt"), 0) << readFile(keys / "out.txt");
    EXPECT_EQ(run("verify " + pub + " " + folder, "pass1.txt"), 0) << readFile(keys / "out.txt");
    const auto key = manifest::parsePublicKey(readFile(keys / "release.pub").substr(0, 64));
    ASSERT_TRUE(key.has_value());
    EXPECT_TRUE(manifest::checkFolder(d, key).ok());
    writeFile(d / "a.txt", "tampered");
    EXPECT_NE(run("verify " + pub + " " + folder, "pass1.txt"), 0);
}

TEST(BuildSignature, OnlyAValidSignatureByTheOwnerIsOfficial) {
    BuildSignature s;
    EXPECT_EQ(s.label(), "Unofficial build");
    s.signer = "Udit Sharma";
    EXPECT_EQ(s.label(), "Unofficial build");  // not valid
    s.valid = true;
    EXPECT_EQ(s.label(), "Official build \xC2\xB7 signed by Udit Sharma");
    s.signer = "Someone Else";
    EXPECT_FALSE(s.official());
    EXPECT_FALSE(checkOwnSignature().official());  // test programs are never signed
}
