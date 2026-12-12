#pragma once

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <random>
#include <sstream>
#include <string>
#include <thread>

#include "TestConfig.h"
#include "core/HostSizing.h"
#include "data/duckdb/DuckDb.h"

namespace eda::test {

// Build-time default overridable by an environment variable of the same name.
inline std::string setting(const char* envName, const char* buildDefault) {
    char* v = nullptr;
    std::size_t n = 0;
    std::string out = buildDefault;
    if (_dupenv_s(&v, &n, envName) == 0 && v && *v) out = v;
    std::free(v);
    return out;
}

// Unique scratch directory under the build tree, removed on destruction.
class TempDir {
public:
    explicit TempDir(const std::string& tag = "t") {
        std::filesystem::path base = setting("EDA_TEST_TMP", EDA_TEST_TMP_DEFAULT);
        if (base.empty()) base = std::filesystem::temp_directory_path() / "eda_tests";
        static std::atomic<int> counter{0};
        std::random_device rd;
        path_ = base / (tag + "_" + std::to_string(rd()) + "_" + std::to_string(counter++));
        std::filesystem::create_directories(path_);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    const std::filesystem::path& path() const { return path_; }
    std::filesystem::path operator/(const std::string& name) const { return path_ / name; }

private:
    std::filesystem::path path_;
};

inline void writeText(const std::filesystem::path& p, const std::string& text) {
    std::ofstream f(p, std::ios::binary);
    f << text;
}

inline std::string readBinary(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

struct DbFixture {
    std::shared_ptr<data::Database> db;
    data::Connection conn;
};

// Tests run under the low-spec profile (the minimum supported PC: DuckDB 2 threads / 3 GB, worker
// 1.5 GB; core/HostSizing.h), so they behave the same on this workstation and on an 8 GB laptop.
inline DbFixture openMemoryDb(int threads = lowSpecProfile().duckdbThreads) {
    data::DatabaseConfig cfg;
    cfg.threads = threads;
    cfg.memoryLimit = lowSpecProfile().duckdbMemoryLimit();
    auto db = data::Database::open(cfg);
    EXPECT_TRUE(db.isOk()) << db.status().toString();
    auto conn = data::Connection::connect(*db);
    EXPECT_TRUE(conn.isOk()) << conn.status().toString();
    return {*db, std::move(*conn)};
}

inline bool waitUntil(const std::function<bool()>& pred, std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return pred();
}

// A query that keeps DuckDB busy for several seconds on any machine (used to
// test cancellation); it never completes within test time budgets.
inline const char* kLongRunningQuery =
    "SELECT sum(hash(a.range * b.range)) FROM range(200000000) a, range(1000) b";

}  // namespace eda::test

#define EDA_ASSERT_OK(expr)                                      \
    do {                                                         \
        const auto& eda_s__ = (expr);                            \
        ASSERT_TRUE(eda_s__.isOk()) << eda_s__.status().toString(); \
    } while (0)
