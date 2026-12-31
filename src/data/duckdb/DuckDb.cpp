#include "data/duckdb/DuckDb.h"

#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

#include "core/Logger.h"
#include "core/Paths.h"
#include "core/Stopwatch.h"

namespace eda::data {

namespace {

Status classifyError(const char* message, duckdb_error_type type, const CancellationToken* token) {
    std::string msg = message ? message : "unknown DuckDB error";
    if ((token && token->isCancelled()) || type == DUCKDB_ERROR_INTERRUPT ||
        msg.rfind("INTERRUPT", 0) == 0) {
        return Status::cancelled("Query cancelled");
    }
    if (type == DUCKDB_ERROR_OUT_OF_MEMORY || msg.rfind("Out of Memory", 0) == 0)
        return {ErrorCode::OutOfMemory, msg};
    if (type == DUCKDB_ERROR_IO || msg.rfind("IO Error", 0) == 0) return {ErrorCode::IoError, msg};
    return {ErrorCode::QueryError, msg};
}

}  // namespace

// ---------------------------------------------------------------- Database
Result<std::shared_ptr<Database>> Database::open(const DatabaseConfig& config) {
    if (!config.path.empty() && config.path != ":memory:") {
        // ".wal" and spill files get longer names
        const std::u8string utf8(config.path.begin(), config.path.end());
        if (Status len = checkPathLength(std::filesystem::path(utf8), 4); !len.isOk()) return len;
    }
    duckdb_config cfg = nullptr;
    if (duckdb_create_config(&cfg) == DuckDBError) return Status(ErrorCode::Internal, "duckdb_create_config failed");

    auto set = [&](const char* name, const std::string& value, bool required) -> Status {
        if (duckdb_set_config(cfg, name, value.c_str()) == DuckDBError) {
            if (required) return {ErrorCode::InvalidArgument, std::string("Invalid DuckDB option ") + name + "=" + value};
            logWarn("duckdb", "Optional DuckDB option rejected", {field("option", name), field("value", value)});
        }
        return Status::ok();
    };
    Status st;
    if (config.threads > 0 && st.isOk()) st = set("threads", std::to_string(config.threads), true);
    if (!config.memoryLimit.empty() && st.isOk()) st = set("memory_limit", config.memoryLimit, true);
    if (!config.tempDirectory.empty() && st.isOk()) {
        std::error_code ec;
        std::filesystem::create_directories(config.tempDirectory, ec);
        st = set("temp_directory", config.tempDirectory.generic_string(), true);
    }
    if (!config.maxTempDirectorySize.empty() && st.isOk()) st = set("max_temp_directory_size", config.maxTempDirectorySize, true);
    // v1.5 Z1: kept on, explicitly. preserve_insertion_order is a GLOBAL setting in DuckDB 1.5: off, an import
    // may store rows out of file order, and the grid pages by rowid (QUESTIONS #124). Aggregates, windows and
    // sorts do not keep it anyway, so the checks lose nothing by it.
    if (st.isOk()) st = set("preserve_insertion_order", "true", true);
    // Offline-first: never download or load an extension by itself (json, parquet and icu are built in).
    for (const char* name : {"autoinstall_known_extensions", "autoload_known_extensions"})
        if (st.isOk()) st = set(name, "false", true);
    // enable_progress_bar is a client setting in DuckDB 1.5 (rejected by duckdb_set_config);
    // Connection::connect applies it per connection.
    if (!st.isOk()) {
        duckdb_destroy_config(&cfg);
        return st;
    }

    std::shared_ptr<Database> db(new Database());
    db->config_ = config;
    char* err = nullptr;
    const duckdb_state rc = duckdb_open_ext(config.path.c_str(), &db->db_, cfg, &err);
    duckdb_destroy_config(&cfg);
    if (rc == DuckDBError) {
        std::string msg = err ? err : "duckdb_open_ext failed";
        if (err) duckdb_free(err);
        return Status(ErrorCode::IoError, "Cannot open DuckDB database '" + config.path + "': " + msg);
    }
    logInfo("duckdb", "Database opened",
            {field("path", config.path), field("version", libraryVersion()), field("threads", config.threads),
             field("memory_limit", config.memoryLimit), field("temp_dir", config.tempDirectory.generic_string()),
             field("max_temp_size", config.maxTempDirectorySize)});
    return db;
}

Database::~Database() {
    if (db_) duckdb_close(&db_);
}

std::string Database::libraryVersion() { return duckdb_library_version(); }

// -------------------------------------------------------------- Connection
Result<Connection> Connection::connect(std::shared_ptr<Database> db) {
    if (!db) return Status(ErrorCode::InvalidArgument, "null database");
    Connection c;
    if (duckdb_connect(db->handle(), &c.conn_) == DuckDBError)
        return Status(ErrorCode::Internal, "duckdb_connect failed");
    if (db->config().enableProgress) {
        // Required for duckdb_query_progress(); printing stays off (no console in the GUI).
        duckdb_result r;
        const bool ok =
            duckdb_query(c.conn_, "SET enable_progress_bar = true; SET enable_progress_bar_print = false", &r) !=
            DuckDBError;
        std::string msg = ok ? std::string() : std::string(duckdb_result_error(&r) ? duckdb_result_error(&r) : "");
        duckdb_destroy_result(&r);
        if (!ok) return Status(ErrorCode::Internal, "Cannot enable DuckDB query progress: " + msg);
    }
    c.db_ = std::move(db);
    return c;
}

Connection::Connection(Connection&& o) noexcept : db_(std::move(o.db_)), conn_(o.conn_) { o.conn_ = nullptr; }

Connection& Connection::operator=(Connection&& o) noexcept {
    if (this != &o) {
        if (conn_) duckdb_disconnect(&conn_);
        db_ = std::move(o.db_);
        conn_ = o.conn_;
        o.conn_ = nullptr;
    }
    return *this;
}

Connection::~Connection() {
    if (conn_) duckdb_disconnect(&conn_);
}

void Connection::interrupt() const {
    if (conn_) duckdb_interrupt(conn_);
}

// --------------------------------------------------------------- DataChunk
DataChunk& DataChunk::operator=(DataChunk&& o) noexcept {
    if (this != &o) {
        if (chunk_) duckdb_destroy_data_chunk(&chunk_);
        chunk_ = o.chunk_;
        o.chunk_ = nullptr;
    }
    return *this;
}
DataChunk::~DataChunk() {
    if (chunk_) duckdb_destroy_data_chunk(&chunk_);
}
std::uint64_t DataChunk::size() const { return chunk_ ? duckdb_data_chunk_get_size(chunk_) : 0; }
std::uint64_t DataChunk::columnCount() const { return chunk_ ? duckdb_data_chunk_get_column_count(chunk_) : 0; }
duckdb_vector DataChunk::vector(std::uint64_t col) const { return duckdb_data_chunk_get_vector(chunk_, col); }

// ------------------------------------------------------------- QueryResult
QueryResult::QueryResult(QueryResult&& o) noexcept : result_(o.result_), owned_(o.owned_) {
    o.owned_ = false;
    o.result_ = {};
}

QueryResult& QueryResult::operator=(QueryResult&& o) noexcept {
    if (this != &o) {
        if (owned_) duckdb_destroy_result(&result_);
        result_ = o.result_;
        owned_ = o.owned_;
        o.owned_ = false;
        o.result_ = {};
    }
    return *this;
}

QueryResult::~QueryResult() {
    if (owned_) duckdb_destroy_result(&result_);
}

std::uint64_t QueryResult::columnCount() { return duckdb_column_count(&result_); }
std::string QueryResult::columnName(std::uint64_t col) {
    const char* n = duckdb_column_name(&result_, col);
    return n ? n : "";
}
duckdb_type QueryResult::columnType(std::uint64_t col) { return duckdb_column_type(&result_, col); }

Result<DataChunk> QueryResult::fetchChunk() {
    duckdb_data_chunk c = duckdb_fetch_chunk(result_);
    if (!c) {
        if (const char* err = duckdb_result_error(&result_))
            return classifyError(err, duckdb_result_error_type(&result_), nullptr);
        return DataChunk{};
    }
    return DataChunk(c);
}

// ----------------------------------------------------------------- execute
ExecStats& threadExecStats() {
    thread_local ExecStats stats;
    return stats;
}

namespace {
// Adds the wall time of one execute() call to the thread's ExecStats on every return path.
struct WallScope {
    Stopwatch sw;
    ~WallScope() {
        auto& s = threadExecStats();
        s.wallMs += sw.elapsedMs();
        ++s.queries;
    }
};
// Waits briefly while DuckDB's worker threads finish the remaining tasks of a query.
// std::this_thread::sleep_for(1ms) is rounded up to the system timer resolution on Windows (10 ms
// measured on the development PC), which added ~8.5 ms to every short query. A high-resolution
// waitable timer (Windows 10 1803+) waits ~0.1 ms without timeBeginPeriod, which would raise the
// timer rate for the whole machine.
void waitForWorkerThreads() {
#ifdef _WIN32
    struct Timer {
        HANDLE h = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        ~Timer() { if (h) CloseHandle(h); }
    };
    thread_local Timer timer;
    if (timer.h) {
        LARGE_INTEGER due;
        due.QuadPart = -1000;  // relative, 100 ns units: 0.1 ms
        if (SetWaitableTimer(timer.h, &due, 0, nullptr, nullptr, FALSE)) {
            WaitForSingleObject(timer.h, INFINITE);
            return;
        }
    }
#endif
    std::this_thread::sleep_for(std::chrono::microseconds(100));
}

// Times a DuckDB call into ExecStats::duckdbMs.
template <class F>
auto inDuckDb(F&& f) {
    Stopwatch sw;
    auto r = f();
    threadExecStats().duckdbMs += sw.elapsedMs();
    return r;
}
}  // namespace

Result<QueryResult> execute(Connection& conn, std::string_view sql, const ExecuteOptions& options) {
    WallScope wall;
    const CancellationToken* token = options.token;
    if (token && token->isCancelled()) return Status::cancelled("Query cancelled before start");

    const std::string sqlText(sql);
    duckdb_prepared_statement stmt = nullptr;
    if (inDuckDb([&] { return duckdb_prepare(conn.handle(), sqlText.c_str(), &stmt); }) == DuckDBError) {
        std::string msg = duckdb_prepare_error(stmt) ? duckdb_prepare_error(stmt) : "prepare failed";
        duckdb_destroy_prepare(&stmt);
        // Binding can already touch files (e.g. read_csv globbing in DuckDB 1.5), so classify IO errors too.
        return classifyError(msg.c_str(), DUCKDB_ERROR_INVALID, nullptr);
    }

    ScopedCancelCallback guard(token, [h = conn.handle()] { duckdb_interrupt(h); });

    duckdb_pending_result pending = nullptr;
    const duckdb_state prc = inDuckDb([&] { return duckdb_pending_prepared(stmt, &pending); });
    duckdb_destroy_prepare(&stmt);
    if (prc == DuckDBError) {
        Status s = classifyError(duckdb_pending_error(pending), DUCKDB_ERROR_INVALID, token);
        duckdb_destroy_pending(&pending);
        return s;
    }

    Stopwatch sinceReport;
    for (;;) {
        const duckdb_pending_state ps = inDuckDb([&] { return duckdb_pending_execute_task(pending); });
        if (ps == DUCKDB_PENDING_RESULT_READY) break;
        if (ps == DUCKDB_PENDING_ERROR) {
            Status s = classifyError(duckdb_pending_error(pending), DUCKDB_ERROR_INVALID, token);
            duckdb_destroy_pending(&pending);
            return s;
        }
        if (ps == DUCKDB_PENDING_NO_TASKS_AVAILABLE) {
            // Other DuckDB worker threads are busy; avoid spinning this core.
            Stopwatch waitSw;
            waitForWorkerThreads();
            auto& st = threadExecStats();
            st.waitMs += waitSw.elapsedMs();
            ++st.waits;
        }
        if (options.progress && sinceReport.elapsedMs() >= static_cast<double>(options.progressInterval.count())) {
            sinceReport.restart();
            const duckdb_query_progress_type qp = duckdb_query_progress(conn.handle());
            ProgressUpdate u;
            u.fraction = qp.percentage < 0 ? -1.0 : qp.percentage / 100.0;
            u.rowsProcessed = qp.rows_processed;
            u.rowsTotal = qp.total_rows_to_process;
            u.stage = options.stage;
            options.progress(u);
        }
    }

    QueryResult qr;
    const duckdb_state erc = inDuckDb([&] { return duckdb_execute_pending(pending, &qr.result_); });
    duckdb_destroy_pending(&pending);
    qr.owned_ = true;
    if (erc == DuckDBError) {
        return classifyError(duckdb_result_error(&qr.result_), duckdb_result_error_type(&qr.result_), token);
    }
    return qr;
}

Status executeStatement(Connection& conn, std::string_view sql, const ExecuteOptions& options) {
    auto r = execute(conn, sql, options);
    if (r && options.onStatement) options.onStatement(sql);
    return r.status();
}

namespace {
template <typename T>
Result<T> scalar(Connection& conn, std::string_view sql, const ExecuteOptions& options) {
    EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, sql, options));
    if (qr.columnCount() < 1) return Status(ErrorCode::QueryError, "scalar query returned no columns");
    EDA_ASSIGN_OR_RETURN(DataChunk chunk, qr.fetchChunk());
    if (!chunk.valid() || chunk.size() == 0) return Status(ErrorCode::QueryError, "scalar query returned no rows");
    duckdb_vector vec = chunk.vector(0);
    if (uint64_t* validity = duckdb_vector_get_validity(vec); validity && !duckdb_validity_row_is_valid(validity, 0))
        return Status(ErrorCode::QueryError, "scalar query returned NULL");
    duckdb_logical_type lt = duckdb_vector_get_column_type(vec);
    const duckdb_type t = duckdb_get_type_id(lt);
    duckdb_destroy_logical_type(&lt);
    void* data = duckdb_vector_get_data(vec);

    if constexpr (std::is_same_v<T, std::string>) {
        if (t != DUCKDB_TYPE_VARCHAR) return Status(ErrorCode::QueryError, "scalar is not VARCHAR");
        auto* s = static_cast<duckdb_string_t*>(data);
        return std::string(duckdb_string_t_data(s), duckdb_string_t_length(*s));
    } else {
        double asDouble = 0.0;
        std::int64_t asInt = 0;
        bool isInt = true;
        switch (t) {
            case DUCKDB_TYPE_BIGINT: asInt = static_cast<std::int64_t*>(data)[0]; break;
            case DUCKDB_TYPE_INTEGER: asInt = static_cast<std::int32_t*>(data)[0]; break;
            case DUCKDB_TYPE_SMALLINT: asInt = static_cast<std::int16_t*>(data)[0]; break;
            case DUCKDB_TYPE_UBIGINT: asInt = static_cast<std::int64_t>(static_cast<std::uint64_t*>(data)[0]); break;
            case DUCKDB_TYPE_HUGEINT: {
                const auto h = static_cast<duckdb_hugeint*>(data)[0];
                const bool fits = (h.upper == 0 && h.lower <= static_cast<std::uint64_t>(INT64_MAX)) ||
                                  (h.upper == -1 && h.lower > static_cast<std::uint64_t>(INT64_MAX));
                if (!fits) return Status(ErrorCode::QueryError, "HUGEINT scalar exceeds int64 range");
                asInt = static_cast<std::int64_t>(h.lower);
                break;
            }
            case DUCKDB_TYPE_DOUBLE: asDouble = static_cast<double*>(data)[0]; isInt = false; break;
            case DUCKDB_TYPE_FLOAT: asDouble = static_cast<float*>(data)[0]; isInt = false; break;
            default: return Status(ErrorCode::QueryError, "unsupported scalar type id " + std::to_string(t));
        }
        if constexpr (std::is_same_v<T, std::int64_t>) {
            if (!isInt) return Status(ErrorCode::QueryError, "scalar is floating point, expected integer");
            return asInt;
        } else {
            return isInt ? static_cast<double>(asInt) : asDouble;
        }
    }
}
}  // namespace

Result<std::int64_t> queryInt64(Connection& c, std::string_view sql, const ExecuteOptions& o) {
    return scalar<std::int64_t>(c, sql, o);
}
Result<double> queryDouble(Connection& c, std::string_view sql, const ExecuteOptions& o) {
    return scalar<double>(c, sql, o);
}
Result<std::string> queryString(Connection& c, std::string_view sql, const ExecuteOptions& o) {
    return scalar<std::string>(c, sql, o);
}

std::string quoteIdentifier(std::string_view ident) {
    std::string out = "\"";
    for (char ch : ident) {
        if (ch == '"') out += '"';
        out += ch;
    }
    return out + "\"";
}

std::string quoteLiteral(std::string_view text) {
    std::string out = "'";
    for (char ch : text) {
        if (ch == '\'') out += '\'';
        out += ch;
    }
    return out + "'";
}

std::string sqlPath(const std::filesystem::path& p) {
    const auto u8 = p.generic_u8string();
    return quoteLiteral(std::string_view(reinterpret_cast<const char*>(u8.data()), u8.size()));
}

}  // namespace eda::data
