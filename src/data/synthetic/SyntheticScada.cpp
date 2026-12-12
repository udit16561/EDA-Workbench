#include "data/synthetic/SyntheticScada.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <numbers>
#include <vector>

#include "core/Logger.h"
#include "core/Stopwatch.h"

namespace eda::data::synthetic {

namespace {

constexpr double kTwoPi = 2.0 * std::numbers::pi;

std::uint64_t splitmix64(std::uint64_t x) {
    std::uint64_t z = x + 0x9E3779B97F4A7C15ULL;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

double normal(std::uint64_t seed, std::uint64_t row, std::uint32_t col) {
    const double u1 = uniform01(seed, row, col);
    const double u2 = uniform01(seed, row, col + 32);
    return std::sqrt(-2.0 * std::log(u1)) * std::cos(kTwoPi * u2);
}

double round3(double v) { return std::round(v * 1000.0) / 1000.0; }

// Wind regime shared by all turbines at a time step (diurnal + weekly cycle).
double baseWind(std::uint64_t step) {
    const double s = static_cast<double>(step);
    return 7.5 + 3.0 * std::sin(kTwoPi * s / 144.0) + 2.0 * std::sin(kTwoPi * s / (144.0 * 7.0));
}

double turbineWind(const ScadaSpec& spec, std::uint64_t row) {
    const std::uint64_t step = row / spec.turbines;
    const std::uint64_t turbine = row % spec.turbines;
    const double factor = 0.85 + 0.3 * uniform01(spec.seed, turbine, 63);  // fixed per turbine (site effect)
    return round3(std::clamp(baseWind(step) * factor + 1.5 * normal(spec.seed, row, 1), 0.0, 35.0));
}

double powerCurve(double v) {
    if (v < 3.0 || v > 25.0) return 0.0;
    if (v >= 12.0) return 3000.0;
    const double x = (v - 3.0) / 9.0;
    return 3000.0 * x * x * x;
}

bool tempsRowMissing(const ScadaSpec& spec, std::uint64_t row) {
    return splitmix64(spec.seed ^ 0xABCDEF0123ULL ^ (row * 0x9E37ULL)) % 50 == 0;  // ~2%
}

// Minimal chunked appender over the C API: builds 2048-row data chunks and
// appends them, which is far faster than per-value duckdb_append_* calls.
class ChunkAppender {
public:
    static Result<ChunkAppender> create(Connection& conn, const std::string& table) {
        ChunkAppender a;
        if (duckdb_appender_create(conn.handle(), nullptr, table.c_str(), &a.app_) == DuckDBError) {
            Status st = a.error("duckdb_appender_create");
            return st;
        }
        const auto n = duckdb_appender_column_count(a.app_);
        for (std::uint64_t i = 0; i < n; ++i) a.types_.push_back(duckdb_appender_column_type(a.app_, i));
        return a;
    }
    ChunkAppender(ChunkAppender&& o) noexcept : app_(o.app_), types_(std::move(o.types_)) {
        o.app_ = nullptr;
        o.types_.clear();
    }
    ~ChunkAppender() {
        for (auto& t : types_) duckdb_destroy_logical_type(&t);
        if (app_) duckdb_appender_destroy(&app_);
    }

    // fill(chunk, rowsInChunk) writes vectors; returns number of rows actually written.
    Status appendChunk(const std::function<std::uint64_t(duckdb_data_chunk)>& fill) {
        duckdb_data_chunk chunk = duckdb_create_data_chunk(types_.data(), types_.size());
        const std::uint64_t rows = fill(chunk);
        duckdb_data_chunk_set_size(chunk, rows);
        const duckdb_state rc = rows ? duckdb_append_data_chunk(app_, chunk) : DuckDBSuccess;
        duckdb_destroy_data_chunk(&chunk);
        return rc == DuckDBError ? error("duckdb_append_data_chunk") : Status::ok();
    }

    Status close() {
        if (duckdb_appender_close(app_) == DuckDBError) return error("duckdb_appender_close");
        return Status::ok();
    }

private:
    ChunkAppender() = default;
    Status error(const char* what) {
        std::string msg = what;
        if (app_) {
            duckdb_error_data e = duckdb_appender_error_data(app_);
            if (e) {
                if (duckdb_error_data_has_error(e)) msg += std::string(": ") + duckdb_error_data_message(e);
                duckdb_destroy_error_data(&e);
            }
        }
        return {ErrorCode::QueryError, msg};
    }
    duckdb_appender app_ = nullptr;
    std::vector<duckdb_logical_type> types_;
};

template <typename T>
T* col(duckdb_data_chunk chunk, std::uint64_t i) {
    return static_cast<T*>(duckdb_vector_get_data(duckdb_data_chunk_get_vector(chunk, i)));
}

void setNull(duckdb_data_chunk chunk, std::uint64_t colIdx, std::uint64_t row) {
    duckdb_vector v = duckdb_data_chunk_get_vector(chunk, colIdx);
    duckdb_vector_ensure_validity_writable(v);
    duckdb_validity_set_row_invalid(duckdb_vector_get_validity(v), row);
}

std::string turbineName(std::uint64_t idx) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "WTG-%03llu", static_cast<unsigned long long>(idx + 1));
    return buf;
}

Status reportAndCheck(const ExecuteOptions& exec, const std::string& stage, std::uint64_t done, std::uint64_t total) {
    if (exec.token && exec.token->isCancelled()) return Status::cancelled("Generation cancelled");
    if (exec.progress) exec.progress({total ? double(done) / double(total) : -1.0, done, total, stage});
    return Status::ok();
}

Status generateScada(Connection& conn, const ScadaSpec& spec, const std::string& rawName, const ExecuteOptions& exec) {
    // SQL needs the quoted identifier; the appender API takes the raw (unquoted) table name.
    const std::string table = quoteIdentifier(rawName);
    EDA_RETURN_IF_ERROR(executeStatement(conn, "CREATE OR REPLACE TABLE " + table +
                                                   " (ts TIMESTAMP, turbine_id BIGINT, turbine_name VARCHAR, "
                                                   "wind_speed DOUBLE, power_kw DOUBLE, rotor_rpm DOUBLE, "
                                                   "nacelle_dir DOUBLE, ambient_temp DOUBLE, status_code BIGINT, "
                                                   "curtailed BOOLEAN)"));
    EDA_ASSIGN_OR_RETURN(ChunkAppender app, ChunkAppender::create(conn, rawName));
    std::vector<std::string> names(spec.turbines);
    for (std::uint32_t t = 0; t < spec.turbines; ++t) names[t] = turbineName(t);
    const std::uint64_t vsize = duckdb_vector_size();

    for (std::uint64_t base = 0; base < spec.rows; base += vsize) {
        const std::uint64_t n = std::min<std::uint64_t>(vsize, spec.rows - base);
        EDA_RETURN_IF_ERROR(app.appendChunk([&](duckdb_data_chunk chunk) {
            auto* ts = col<duckdb_timestamp>(chunk, 0);
            auto* tid = col<std::int64_t>(chunk, 1);
            duckdb_vector nameVec = duckdb_data_chunk_get_vector(chunk, 2);
            auto* ws = col<double>(chunk, 3);
            auto* pw = col<double>(chunk, 4);
            auto* rpm = col<double>(chunk, 5);
            auto* dir = col<double>(chunk, 6);
            auto* temp = col<double>(chunk, 7);
            auto* status = col<std::int64_t>(chunk, 8);
            auto* curt = col<bool>(chunk, 9);
            for (std::uint64_t r = 0; r < n; ++r) {
                const std::uint64_t row = base + r;
                const std::uint64_t step = row / spec.turbines;
                const std::uint32_t turbine = static_cast<std::uint32_t>(row % spec.turbines);
                const std::int64_t epoch = spec.startEpochSec + static_cast<std::int64_t>(step) * spec.intervalSec;
                ts[r].micros = epoch * 1'000'000;
                tid[r] = static_cast<std::int64_t>(turbine + 1);
                duckdb_vector_assign_string_element(nameVec, r, names[turbine].c_str());
                const double v = turbineWind(spec, row);
                ws[r] = v;
                const double us = uniform01(spec.seed, row, 5);
                status[r] = us < 0.95 ? 0 : (us < 0.98 ? 1 : (us < 0.995 ? 2 : 3));
                curt[r] = uniform01(spec.seed, row, 6) < 0.03;
                double p = std::clamp(powerCurve(v) + 30.0 * normal(spec.seed, row, 2), 0.0, 3100.0);
                if (status[r] != 0) p = 0.0;
                if (curt[r]) p = std::min(p, 1500.0);
                pw[r] = round3(p);
                if (uniform01(spec.seed, row, 7) < spec.nullRate) setNull(chunk, 4, r);
                rpm[r] = v < 3.0 ? 0.0 : round3(std::min(14.8, 4.0 + 0.9 * v) + 0.2 * normal(spec.seed, row, 3));
                dir[r] = round3(std::fmod(200.0 + 60.0 * std::sin(double(step) / 500.0) +
                                              20.0 * normal(spec.seed, row, 4) + 720.0, 360.0));
                const double day = double(step) / 144.0;
                temp[r] = round3(10.0 + 12.0 * std::sin(kTwoPi * (day - 100.0) / 365.0) +
                                 4.0 * std::sin(kTwoPi * day) + 1.5 * normal(spec.seed, row, 8));
                if (uniform01(spec.seed, row, 9) < spec.nullRate / 2) setNull(chunk, 7, r);
            }
            return n;
        }));
        EDA_RETURN_IF_ERROR(reportAndCheck(exec, "Generating SCADA", base + n, spec.rows));
    }
    return app.close();
}

Status generateTemps(Connection& conn, const ScadaSpec& spec, const std::string& rawName, const ExecuteOptions& exec) {
    // SQL needs the quoted identifier; the appender API takes the raw (unquoted) table name.
    const std::string table = quoteIdentifier(rawName);
    EDA_RETURN_IF_ERROR(executeStatement(conn, "CREATE OR REPLACE TABLE " + table +
                                                   " (ts TIMESTAMP, turbine_id BIGINT, gearbox_temp DOUBLE, "
                                                   "generator_temp DOUBLE, grid_voltage DOUBLE)"));
    EDA_ASSIGN_OR_RETURN(ChunkAppender app, ChunkAppender::create(conn, rawName));
    const std::uint64_t vsize = duckdb_vector_size();
    std::uint64_t row = 0;
    while (row < spec.rows) {
        EDA_RETURN_IF_ERROR(app.appendChunk([&](duckdb_data_chunk chunk) {
            auto* ts = col<duckdb_timestamp>(chunk, 0);
            auto* tid = col<std::int64_t>(chunk, 1);
            auto* gb = col<double>(chunk, 2);
            auto* gen = col<double>(chunk, 3);
            auto* volt = col<double>(chunk, 4);
            std::uint64_t r = 0;
            for (; r < vsize && row < spec.rows; ++row) {
                if (tempsRowMissing(spec, row)) continue;
                const std::uint64_t step = row / spec.turbines;
                ts[r].micros = (spec.startEpochSec + static_cast<std::int64_t>(step) * spec.intervalSec) * 1'000'000;
                tid[r] = static_cast<std::int64_t>(row % spec.turbines + 1);
                const double v = turbineWind(spec, row);
                gb[r] = round3(45.0 + 2.0 * v + 2.0 * normal(spec.seed, row, 10));
                gen[r] = round3(55.0 + 2.5 * v + 3.0 * normal(spec.seed, row, 11));
                volt[r] = round3(690.0 + 5.0 * normal(spec.seed, row, 12));
                ++r;
            }
            return r;
        }));
        EDA_RETURN_IF_ERROR(reportAndCheck(exec, "Generating temperatures", row, spec.rows));
    }
    return app.close();
}

Status generateMast(Connection& conn, const ScadaSpec& spec, const std::string& rawName, const ExecuteOptions& exec) {
    // SQL needs the quoted identifier; the appender API takes the raw (unquoted) table name.
    const std::string table = quoteIdentifier(rawName);
    EDA_RETURN_IF_ERROR(executeStatement(conn, "CREATE OR REPLACE TABLE " + table +
                                                   " (mast_ts TIMESTAMP, mast_wind_speed DOUBLE, "
                                                   "mast_wind_dir DOUBLE, air_density DOUBLE)"));
    EDA_ASSIGN_OR_RETURN(ChunkAppender app, ChunkAppender::create(conn, rawName));
    const std::uint64_t steps = (spec.rows + spec.turbines - 1) / spec.turbines;
    const std::uint64_t vsize = duckdb_vector_size();
    const std::uint64_t mastSeed = spec.seed ^ 0x5151515151ULL;
    std::uint64_t step = 0;
    while (step < steps) {
        EDA_RETURN_IF_ERROR(app.appendChunk([&](duckdb_data_chunk chunk) {
            auto* ts = col<duckdb_timestamp>(chunk, 0);
            auto* ws = col<double>(chunk, 1);
            auto* wd = col<double>(chunk, 2);
            auto* rho = col<double>(chunk, 3);
            std::uint64_t r = 0;
            for (; r < vsize && step < steps; ++step) {
                if (uniform01(mastSeed, step, 0) < 0.01) continue;  // 1% logger gaps
                // The mast logs 1..240 s BEFORE each 600 s slot. This matches the backward as-of join
                // (s.ts >= m.mast_ts): the slot's own reading is always <= 4 min back and the previous
                // slot's is always > 10 min back, so a 10 min tolerance never matches the wrong interval.
                // Consecutive gaps stay >= 361 s, so timestamps are strictly increasing.
                const auto jitter = -1 - static_cast<std::int64_t>(std::llround(uniform01(mastSeed, step, 1) * 239.0));
                ts[r].micros =
                    (spec.startEpochSec + static_cast<std::int64_t>(step) * spec.intervalSec + jitter) * 1'000'000;
                ws[r] = round3(std::max(0.0, baseWind(step) + 0.5 * normal(mastSeed, step, 2)));
                wd[r] = round3(std::fmod(200.0 + 60.0 * std::sin(double(step) / 500.0) + 720.0, 360.0));
                rho[r] = round3(1.225 + 0.02 * normal(mastSeed, step, 3));
                ++r;
            }
            return r;
        }));
        EDA_RETURN_IF_ERROR(reportAndCheck(exec, "Generating met mast", step, steps));
    }
    return app.close();
}

Status generateTurbines(Connection& conn, const ScadaSpec& spec, const std::string& table) {
    EDA_RETURN_IF_ERROR(executeStatement(conn, "CREATE OR REPLACE TABLE " + table +
                                                   " (turbine_id BIGINT, turbine_name VARCHAR, model VARCHAR, "
                                                   "capacity_kw BIGINT, hub_height_m DOUBLE)"));
    std::string sql = "INSERT INTO " + table + " VALUES ";
    for (std::uint32_t t = 0; t < spec.turbines; ++t) {
        const bool a = t % 2 == 0;
        sql += (t ? "," : "") + std::string("(") + std::to_string(t + 1) + ",'" + turbineName(t) + "','" +
               (a ? "WT-3.0-112" : "WT-3.45-117") + "'," + (a ? "3000" : "3450") + "," + (a ? "105.0" : "117.0") + ")";
    }
    return executeStatement(conn, sql);
}

}  // namespace

double uniform01(std::uint64_t seed, std::uint64_t row, std::uint32_t column) {
    const std::uint64_t h = splitmix64(splitmix64(seed ^ (std::uint64_t(column) * 0xD1B54A32D192ED03ULL)) ^ row);
    return (static_cast<double>(h >> 11) + 0.5) * 0x1.0p-53;  // open interval (0, 1)
}

Status generateAll(Connection& conn, const ScadaSpec& spec, const std::string& prefix, const ExecuteOptions& exec) {
    if (spec.rows == 0 || spec.turbines == 0) return {ErrorCode::InvalidArgument, "rows and turbines must be > 0"};
    Stopwatch sw;
    EDA_RETURN_IF_ERROR(generateScada(conn, spec, prefix + "scada", exec));
    EDA_RETURN_IF_ERROR(generateTemps(conn, spec, prefix + "scada_temps", exec));
    EDA_RETURN_IF_ERROR(generateMast(conn, spec, prefix + "met_mast", exec));
    EDA_RETURN_IF_ERROR(generateTurbines(conn, spec, quoteIdentifier(prefix + "turbines")));
    logInfo("synthetic", "Synthetic SCADA generated",
            {field("rows", spec.rows), field("turbines", static_cast<int>(spec.turbines)),
             field("seed", spec.seed), field("ms", sw.elapsedMs())});
    return Status::ok();
}

Result<ExportedFiles> exportFiles(Connection& conn, const std::filesystem::path& dir, const std::string& baseName,
                                  const std::string& prefix, const ExecuteOptions& exec) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) return Status(ErrorCode::IoError, "cannot create " + dir.generic_string() + ": " + ec.message());
    ExportedFiles f;
    f.scadaCsv = dir / (baseName + "_scada.csv");
    f.scadaParquet = dir / (baseName + "_scada.parquet");
    f.tempsParquet = dir / (baseName + "_scada_temps.parquet");
    f.mastParquet = dir / (baseName + "_met_mast.parquet");
    f.mastCsv = dir / (baseName + "_met_mast.csv");
    f.turbinesCsv = dir / (baseName + "_turbines.csv");

    struct Job {
        std::string table;
        std::filesystem::path path;
        bool parquet;
    };
    const Job jobs[] = {{prefix + "scada", f.scadaCsv, false},        {prefix + "scada", f.scadaParquet, true},
                        {prefix + "scada_temps", f.tempsParquet, true}, {prefix + "met_mast", f.mastParquet, true},
                        {prefix + "met_mast", f.mastCsv, false},       {prefix + "turbines", f.turbinesCsv, false}};
    ExecuteOptions step = exec;
    for (const auto& j : jobs) {
        step.stage = "Writing " + j.path.filename().string();
        const std::string opts = j.parquet ? "(FORMAT parquet, COMPRESSION zstd)" : "(FORMAT csv, HEADER, DELIMITER ',')";
        if (Status st = executeStatement(conn, "COPY " + quoteIdentifier(j.table) + " TO " + sqlPath(j.path) + " " + opts, step);
            !st.isOk()) {
            std::filesystem::remove(j.path, ec);  // never leave a truncated fixture behind
            return st;
        }
    }
    return f;
}

Result<ExportedFiles> generateFixtureFiles(const ScadaSpec& spec, const std::filesystem::path& dir,
                                           const std::string& baseName, const DatabaseConfig& engine,
                                           const ExecuteOptions& exec) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path scratch = dir / (".gen_" + baseName + ".duckdb");
    auto removeScratch = [&] {
        // The database must be closed before its files can be deleted on Windows.
        for (const char* suffix : {"", ".wal"}) {
            std::filesystem::path p = scratch;
            p += suffix;
            std::filesystem::remove(p, ec);
        }
        std::filesystem::remove_all(dir / (".gen_" + baseName + ".tmp"), ec);
    };
    removeScratch();

    Result<ExportedFiles> result = Status(ErrorCode::Internal, "not run");
    {
        DatabaseConfig cfg = engine;
        cfg.path = scratch.string();
        cfg.tempDirectory = dir / (".gen_" + baseName + ".tmp");
        auto db = Database::open(cfg);
        if (!db) return db.status();
        auto conn = Connection::connect(*db);
        if (!conn) return conn.status();
        Status st = generateAll(*conn, spec, "", exec);
        result = st.isOk() ? exportFiles(*conn, dir, baseName, "", exec) : Result<ExportedFiles>(st);
    }
    removeScratch();
    return result;
}

std::string toString(const ScadaChecksum& c) {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "rows=%lld wind_milli=%lld power_nonnull=%lld power_milli=%lld turbine_sum=%lld epoch_sum=%lld",
                  static_cast<long long>(c.rows), static_cast<long long>(c.sumWindMilli),
                  static_cast<long long>(c.nonNullPower), static_cast<long long>(c.sumPowerMilli),
                  static_cast<long long>(c.sumTurbineId), static_cast<long long>(c.sumEpochSec));
    return buf;
}

Result<ScadaChecksum> scadaChecksum(Connection& conn, const std::string& rel, const ExecuteOptions& exec) {
    // One scan; every aggregate is an exact integer so the result is independent
    // of scan order and thread count.
    const std::string sql =
        "SELECT count(*)::BIGINT, sum(round(wind_speed * 1000))::BIGINT, count(power_kw)::BIGINT, "
        "sum(round(power_kw * 1000))::BIGINT, sum(turbine_id)::BIGINT, sum(epoch_ms(ts) // 1000)::BIGINT FROM " + rel;
    EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, sql, exec));
    EDA_ASSIGN_OR_RETURN(DataChunk chunk, qr.fetchChunk());
    if (!chunk.valid() || chunk.size() != 1) return Status(ErrorCode::QueryError, "checksum returned no row");
    std::int64_t v[6] = {};
    for (int i = 0; i < 6; ++i) {
        duckdb_vector vec = chunk.vector(i);
        uint64_t* validity = duckdb_vector_get_validity(vec);
        v[i] = (validity && !duckdb_validity_row_is_valid(validity, 0)) ? 0
                                                                         : static_cast<std::int64_t*>(duckdb_vector_get_data(vec))[0];
    }
    return ScadaChecksum{v[0], v[1], v[2], v[3], v[4], v[5]};
}

}  // namespace eda::data::synthetic
