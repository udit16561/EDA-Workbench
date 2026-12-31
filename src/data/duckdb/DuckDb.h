#pragma once

// RAII wrapper over the *stable* DuckDB C API (compiled with DUCKDB_API_NO_DEPRECATED).
// Nothing outside src/data includes duckdb.h directly except the Arrow bridge.

#include <duckdb.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "core/CancellationToken.h"
#include "core/Progress.h"
#include "core/Status.h"

namespace eda::data {

struct DatabaseConfig {
    std::string path = ":memory:";          // file path or ":memory:"
    int threads = 0;                        // 0 = DuckDB default (all logical cores)
    std::string memoryLimit;                // e.g. "2GB"; empty = DuckDB default (80% RAM)
    std::filesystem::path tempDirectory;    // spill-to-disk location; empty = DuckDB default
    std::string maxTempDirectorySize;       // v1.5 Z1: cap on spilled data, e.g. "40960MiB"; empty = DuckDB default (90 % of the disk)
    bool enableProgress = true;             // required for duckdb_query_progress()
};

class Database {
public:
    static Result<std::shared_ptr<Database>> open(const DatabaseConfig& config);
    ~Database();
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    duckdb_database handle() const { return db_; }
    const DatabaseConfig& config() const { return config_; }
    static std::string libraryVersion();

private:
    Database() = default;
    duckdb_database db_ = nullptr;
    DatabaseConfig config_;
};

// One connection per thread of use: DuckDB connections must not be used
// concurrently. Connections keep the Database alive.
class Connection {
public:
    static Result<Connection> connect(std::shared_ptr<Database> db);
    Connection(Connection&& other) noexcept;
    Connection& operator=(Connection&& other) noexcept;
    ~Connection();
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    duckdb_connection handle() const { return conn_; }
    const std::shared_ptr<Database>& database() const { return db_; }
    void interrupt() const;  // thread-safe; aborts the running query

private:
    Connection() = default;
    std::shared_ptr<Database> db_;
    duckdb_connection conn_ = nullptr;
};

class DataChunk {
public:
    DataChunk() = default;
    explicit DataChunk(duckdb_data_chunk c) : chunk_(c) {}
    DataChunk(DataChunk&& o) noexcept : chunk_(o.chunk_) { o.chunk_ = nullptr; }
    DataChunk& operator=(DataChunk&& o) noexcept;
    ~DataChunk();
    DataChunk(const DataChunk&) = delete;
    DataChunk& operator=(const DataChunk&) = delete;

    bool valid() const { return chunk_ != nullptr; }
    std::uint64_t size() const;
    std::uint64_t columnCount() const;
    duckdb_vector vector(std::uint64_t col) const;
    duckdb_data_chunk handle() const { return chunk_; }

private:
    duckdb_data_chunk chunk_ = nullptr;
};

struct ExecuteOptions {
    const CancellationToken* token = nullptr;
    ProgressFn progress;
    std::chrono::milliseconds progressInterval{100};
    std::string stage;        // label forwarded in ProgressUpdate
    std::function<void(std::string_view)> onStatement;  // executeStatement reports each statement it ran (recipe export)
};

class QueryResult {
public:
    QueryResult() = default;
    QueryResult(QueryResult&& o) noexcept;
    QueryResult& operator=(QueryResult&& o) noexcept;
    ~QueryResult();
    QueryResult(const QueryResult&) = delete;
    QueryResult& operator=(const QueryResult&) = delete;

    std::uint64_t columnCount();
    std::string columnName(std::uint64_t col);
    duckdb_type columnType(std::uint64_t col);
    // Returns an invalid chunk at the end of the result. Results are always
    // materialized: DuckDB's streaming C API is deprecated (scheduled for removal),
    // so large outputs are streamed in bounded windows instead (see ArrowBridge).
    Result<DataChunk> fetchChunk();

    duckdb_result* raw() { return &result_; }

private:
    friend Result<QueryResult> execute(Connection&, std::string_view, const ExecuteOptions&);
    duckdb_result result_{};
    bool owned_ = false;
};

// Executes a single SQL statement with incremental (pending) execution so that
// cancellation and progress are observed between engine tasks. Cancellation
// also calls duckdb_interrupt() for immediate abort of blocking operators.
Result<QueryResult> execute(Connection& conn, std::string_view sql, const ExecuteOptions& options = {});

// Per-thread accounting of execute() (steady_clock): wall time, time spent inside DuckDB calls
// (prepare, pending setup, execute_task, execute_pending) and time the calling thread spent waiting
// for DuckDB's worker threads (wait/dispatch overhead). Accumulates over all execute() calls on the
// calling thread; reset by assigning {}. Used by eda_bench to report the overhead separately.
struct ExecStats {
    double wallMs = 0, duckdbMs = 0, waitMs = 0;
    std::uint64_t waits = 0, queries = 0;
};
ExecStats& threadExecStats();
Status executeStatement(Connection& conn, std::string_view sql, const ExecuteOptions& options = {});

// Convenience scalar queries (first column of first row). NULL is an error.
Result<std::int64_t> queryInt64(Connection& conn, std::string_view sql, const ExecuteOptions& options = {});
Result<double> queryDouble(Connection& conn, std::string_view sql, const ExecuteOptions& options = {});
Result<std::string> queryString(Connection& conn, std::string_view sql, const ExecuteOptions& options = {});

// SQL text helpers (DuckDB dialect).
std::string quoteIdentifier(std::string_view ident);  // "a""b"
std::string quoteLiteral(std::string_view text);       // 'it''s'
std::string sqlPath(const std::filesystem::path& p);   // quoted literal with forward slashes

}  // namespace eda::data
