// Timestamp-safety semantics of the native engine (DuckDB SQL), on a small
// hand-constructed two-turbine 10-minute dataset with known gaps, duplicates and
// NULLs. These are the SQL patterns later phases build on; every expected value
// below is derived by hand from the fixture.
#include <duckdb.h>

#include <string>

#include "DepCheck.h"

using depcheck::check;

namespace {
duckdb_connection g_con;

std::string str(const std::string& sql) {
    duckdb_result r;
    std::string out = "<error>";
    if (duckdb_query(g_con, sql.c_str(), &r) == DuckDBSuccess) {
        if (duckdb_data_chunk c = duckdb_fetch_chunk(r)) {
            duckdb_vector v = duckdb_data_chunk_get_vector(c, 0);
            uint64_t* valid = duckdb_vector_get_validity(v);
            if (valid && !duckdb_validity_row_is_valid(valid, 0)) out = "NULL";
            else {
                auto* s = static_cast<duckdb_string_t*>(duckdb_vector_get_data(v));
                out = std::string(duckdb_string_t_data(s), duckdb_string_t_length(*s));
            }
            duckdb_destroy_data_chunk(&c);
        }
    } else {
        out = std::string("<error: ") + duckdb_result_error(&r) + ">";
    }
    duckdb_destroy_result(&r);
    return out;
}
// Evaluates a scalar expression as text so every comparison is exact.
std::string q(const std::string& sql) { return str("SELECT (" + sql + ")::VARCHAR"); }
void exec(const std::string& sql) {
    duckdb_result r;
    const bool ok = duckdb_query(g_con, sql.c_str(), &r) == DuckDBSuccess;
    if (!ok) std::printf("  SQL error: %s\n", duckdb_result_error(&r));
    duckdb_destroy_result(&r);
}
}  // namespace

int main() {
    duckdb_database db;
    duckdb_open(nullptr, &db);
    duckdb_connect(db, &g_con);
    exec("SET TimeZone = 'UTC'");

    // Turbine 1: 00:00 .. 01:00 every 10 min, but 00:30 MISSING and 00:40 DUPLICATED; x NULL at 00:20.
    // Turbine 2: 00:00 .. 00:50 every 10 min, complete; values 100.. so cross-turbine leakage is visible.
    exec(R"(CREATE TABLE s AS SELECT * FROM (VALUES
        (1, TIMESTAMP '2024-01-01 00:00', 1.0), (1, TIMESTAMP '2024-01-01 00:10', 2.0),
        (1, TIMESTAMP '2024-01-01 00:20', NULL), (1, TIMESTAMP '2024-01-01 00:40', 5.0),
        (1, TIMESTAMP '2024-01-01 00:40', 5.0), (1, TIMESTAMP '2024-01-01 00:50', 6.0),
        (1, TIMESTAMP '2024-01-01 01:00', 7.0),
        (2, TIMESTAMP '2024-01-01 00:00', 100.0), (2, TIMESTAMP '2024-01-01 00:10', 101.0),
        (2, TIMESTAMP '2024-01-01 00:20', 102.0), (2, TIMESTAMP '2024-01-01 00:30', 103.0),
        (2, TIMESTAMP '2024-01-01 00:40', 104.0), (2, TIMESTAMP '2024-01-01 00:50', 105.0)) t(turbine, ts, x))");

    // 5. Duplicate timestamps: detected per (turbine, ts), and removable deterministically.
    check(q("SELECT count(*) FROM (SELECT turbine, ts FROM s GROUP BY ALL HAVING count(*) > 1)") == "1",
          "duplicate detection: exactly one duplicated (turbine, ts) key");
    exec("CREATE TABLE d AS SELECT DISTINCT ON (turbine, ts) * FROM s ORDER BY turbine, ts");
    check(q("SELECT count(*) FROM d") == "12", "deduplication keeps 12 unique rows (13 - 1 duplicate)");

    // 4. Missing intervals: gaps > 10 min found *within* each turbine only.
    const std::string gaps =
        "SELECT turbine, ts, ts - lag(ts) OVER (PARTITION BY turbine ORDER BY ts) AS dt FROM d";
    check(q("SELECT count(*) FROM (" + gaps + ") WHERE dt > INTERVAL 10 MINUTE") == "1", "exactly one missing interval (turbine 1, 00:30)");
    check(q("SELECT max(ts)::VARCHAR FROM (" + gaps + ") WHERE dt > INTERVAL 10 MINUTE") == "2024-01-01 00:40:00",
          "gap is reported at 00:40 (after the missing 00:30)");
    check(q("SELECT count(*) FROM (SELECT ts - lag(ts) OVER (ORDER BY turbine, ts) dt FROM d) WHERE dt < INTERVAL 0 SECOND") == "1",
          "control: unpartitioned lag sees a NEGATIVE step at the turbine boundary (why PARTITION BY is mandatory)");

    // 3. Lag features never cross turbine boundaries.
    check(q("SELECT lag(x) OVER (PARTITION BY turbine ORDER BY ts) FROM d WHERE turbine = 2 ORDER BY ts LIMIT 1") == "NULL",
          "partitioned lag: first row of turbine 2 has no lag (not turbine 1's last value)");
    check(q("SELECT max(l) FROM (SELECT turbine, lag(x) OVER (PARTITION BY turbine ORDER BY ts) l FROM d) WHERE turbine = 1") == "6.0",
          "turbine-1 lags only contain turbine-1 values");

    // 2. No future-data leakage: trailing windows use only past rows.
    exec("CREATE TABLE f AS SELECT turbine, ts, x, avg(x) OVER (PARTITION BY turbine ORDER BY ts "
         "RANGE BETWEEN INTERVAL 20 MINUTE PRECEDING AND INTERVAL 10 MINUTE PRECEDING) AS past_mean FROM d");
    exec("CREATE TABLE d2 AS SELECT turbine, ts, CASE WHEN ts >= TIMESTAMP '2024-01-01 00:50' THEN x + 1000 ELSE x END AS x FROM d");
    exec("CREATE TABLE f2 AS SELECT turbine, ts, avg(x) OVER (PARTITION BY turbine ORDER BY ts "
         "RANGE BETWEEN INTERVAL 20 MINUTE PRECEDING AND INTERVAL 10 MINUTE PRECEDING) AS past_mean FROM d2");
    check(q("SELECT count(*) FROM f JOIN f2 USING (turbine, ts) WHERE f.ts <= TIMESTAMP '2024-01-01 00:50' "
            "AND f.past_mean IS DISTINCT FROM f2.past_mean") == "0",
          "perturbing future values (>= 00:50) does not change any feature at or before 00:50");
    check(q("SELECT past_mean FROM f WHERE turbine = 1 AND ts = TIMESTAMP '2024-01-01 00:40'") == "NULL",
          "past window ignores the gap: 00:40 has no observations in [00:20, 00:30] with a value (00:20 is NULL)");

    // 7. Group-wise interpolation with a max-gap rule (linear in time, never across turbines).
    exec(R"(CREATE TABLE g AS
        SELECT turbine, ts, x,
               last_value(CASE WHEN x IS NOT NULL THEN ts END IGNORE NULLS) OVER w_prev AS t0,
               last_value(x IGNORE NULLS) OVER w_prev AS x0,
               first_value(CASE WHEN x IS NOT NULL THEN ts END IGNORE NULLS) OVER w_next AS t1,
               first_value(x IGNORE NULLS) OVER w_next AS x1
        FROM d
        WINDOW w_prev AS (PARTITION BY turbine ORDER BY ts ROWS BETWEEN UNBOUNDED PRECEDING AND 1 PRECEDING),
               w_next AS (PARTITION BY turbine ORDER BY ts ROWS BETWEEN 1 FOLLOWING AND UNBOUNDED FOLLOWING))");
    const std::string interp =
        "CASE WHEN x IS NOT NULL THEN x WHEN t1 - t0 <= INTERVAL 30 MINUTE "
        "THEN x0 + (x1 - x0) * epoch(ts - t0) / epoch(t1 - t0) END";
    // 00:20 lies between 00:10 (2.0) and 00:40 (5.0): 30 min span -> 2 + 3 * 10/30 = 3.0
    check(q("SELECT " + interp + " FROM g WHERE turbine = 1 AND ts = TIMESTAMP '2024-01-01 00:20'") == "3.0",
          "linear time interpolation within turbine 1 (00:20 -> 3.0)");
    check(q("SELECT count(*) FROM g WHERE turbine = 2 AND ((x0 IS NOT NULL AND x0 < 100) OR (x1 IS NOT NULL AND x1 < 100))") == "0",
          "interpolation anchors for turbine 2 come only from turbine 2");
    check(q("SELECT (CASE WHEN t1 - t0 <= INTERVAL 20 MINUTE THEN 'filled' ELSE 'left NULL' END) FROM g "
            "WHERE turbine = 1 AND ts = TIMESTAMP '2024-01-01 00:20'") == "left NULL",
          "max-gap rule: with a 20-min limit the 30-min outage is NOT filled");

    // 8. Resampling never manufactures timestamps.
    check(q("SELECT count(*) FROM (SELECT turbine, time_bucket(INTERVAL 30 MINUTE, ts) b, count(*) n FROM d GROUP BY ALL)") == "5",
          "30-min resampling yields only observed buckets (t1: 00:00,00:30,01:00; t2: 00:00,00:30)");
    check(q("SELECT count(*) FROM (SELECT time_bucket(INTERVAL 10 MINUTE, ts) b FROM d WHERE turbine = 1 GROUP BY b) "
            "WHERE b = TIMESTAMP '2024-01-01 00:30'") == "0",
          "10-min resampling does not invent the missing 00:30 bucket");
    check(q("SELECT count(*) FILTER (WHERE NOT observed) FROM (SELECT g.ts, d.ts IS NOT NULL observed FROM "
            "generate_series(TIMESTAMP '2024-01-01 00:00', TIMESTAMP '2024-01-01 01:00', INTERVAL 10 MINUTE) g(ts) "
            "LEFT JOIN d ON d.ts = g.ts AND d.turbine = 1)") == "1",
          "explicit regular grid marks the synthesized 00:30 slot as observed = false");

    // 6. Time zones and irregular frequency.
    check(q("SELECT count(DISTINCT (TIMESTAMPTZ '2024-10-27 00:30:00+00' + INTERVAL (i) HOUR) AT TIME ZONE 'Europe/Berlin') "
            "FROM range(2) r(i)") == "1",
          "DST fall-back: two distinct UTC instants map to the SAME Berlin wall time (store UTC, not local)");
    check(q("SELECT count(DISTINCT TIMESTAMPTZ '2024-10-27 00:30:00+00' + INTERVAL (i) HOUR) FROM range(2) r(i)") == "2",
          "the same two instants stay distinct as TIMESTAMPTZ (UTC)");
    check(q("SELECT epoch(TIMESTAMPTZ '2024-03-31 03:00:00 Europe/Berlin' - TIMESTAMPTZ '2024-03-31 01:00:00 Europe/Berlin')") == "3600.0",
          "DST spring-forward: 01:00 -> 03:00 Berlin local is only 1 hour of real time");
    // Intervals: 590, 600, 600, 610, 1200 s -> median 600 s, one hole > 15 min.
    exec(R"(CREATE TABLE irr AS SELECT * FROM (VALUES (TIMESTAMP '2024-01-01 00:00:00'), (TIMESTAMP '2024-01-01 00:09:50'),
            (TIMESTAMP '2024-01-01 00:19:50'), (TIMESTAMP '2024-01-01 00:29:50'), (TIMESTAMP '2024-01-01 00:40:00'),
            (TIMESTAMP '2024-01-01 01:00:00')) t(ts))");
    check(q("SELECT median(epoch(dt)) FROM (SELECT ts - lag(ts) OVER (ORDER BY ts) dt FROM irr)") == "600.0",
          "irregular series: median interval 600 s identifies the nominal 10-min cadence");
    check(q("SELECT count(*) FROM (SELECT ts - lag(ts) OVER (ORDER BY ts) dt FROM irr) WHERE dt > INTERVAL 15 MINUTE") == "1",
          "irregular series: the one >15-min hole is detected");

    // 1. Chronological train/validation/test split (global time cut-offs, no overlap).
    exec("CREATE TABLE split AS SELECT *, CASE WHEN ts < TIMESTAMP '2024-01-01 00:30' THEN 'train' "
         "WHEN ts < TIMESTAMP '2024-01-01 00:50' THEN 'val' ELSE 'test' END AS part FROM d");
    check(q("SELECT (SELECT max(ts) FROM split WHERE part = 'train') < (SELECT min(ts) FROM split WHERE part = 'val') AND "
            "(SELECT max(ts) FROM split WHERE part = 'val') < (SELECT min(ts) FROM split WHERE part = 'test')") == "true",
          "chronological split: max(train) < min(val) and max(val) < min(test)");
    check(q("SELECT count(*) FROM split") == q("SELECT count(*) FROM d"), "every row is in exactly one partition");

    duckdb_disconnect(&g_con);
    duckdb_close(&db);
    return depcheck::finish("dep_timeseries_duckdb");
}
