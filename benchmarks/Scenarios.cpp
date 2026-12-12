#include "Scenarios.h"

#include <arrow/api.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>

#include <cstdio>

#include "analytics/Audit.h"
#include "analytics/ColumnSummaryService.h"
#include "core/Stopwatch.h"
#include "data/arrow/ArrowBridge.h"
#include "data/arrow/ArrowIpc.h"
#include "data/catalog/PreviewPage.h"

namespace eda::bench {

using namespace eda::data;
namespace fs = std::filesystem;

namespace {

std::string csv(const BenchContext& c) { return "read_csv(" + sqlPath(c.files.scadaCsv) + ")"; }
std::string pq(const BenchContext& c) { return "read_parquet(" + sqlPath(c.files.scadaParquet) + ")"; }
std::string pqTemps(const BenchContext& c) { return "read_parquet(" + sqlPath(c.files.tempsParquet) + ")"; }
std::string pqMast(const BenchContext& c) { return "read_parquet(" + sqlPath(c.files.mastParquet) + ")"; }
std::uint64_t fileBytes(const fs::path& p) {
    std::error_code ec;
    return fs::file_size(p, ec);
}

// Runs a query and renders every value of every row as "a|b|c" (small results only).
Result<std::string> checkOf(BenchContext& c, const std::string& sql) {
    EDA_ASSIGN_OR_RETURN(std::shared_ptr<arrow::Table> t, queryToArrowTable(*c.conn, sql));
    auto flat = t->CombineChunks();
    if (!flat.ok()) return fromArrow(flat.status());
    std::string out, cell;
    for (std::int64_t r = 0; r < (*flat)->num_rows(); ++r) {
        for (int col = 0; col < (*flat)->num_columns(); ++col) {
            const auto& chunks = (*flat)->column(col)->chunks();
            if (!out.empty()) out += "|";
            out += chunks.empty() ? "" : (formatArrowCell(*chunks[0], r, cell) ? cell : "NULL");
        }
    }
    return out;
}

Result<Measurement> query(BenchContext& c, const std::string& sql, std::uint64_t items, std::uint64_t bytes = 0) {
    EDA_ASSIGN_OR_RETURN(std::string chk, checkOf(c, sql));
    return Measurement{chk, items, bytes};
}

Status importTables(BenchContext& c) {
    for (auto [name, scan] : {std::pair{"scada", pq(c)}, std::pair{"temps", pqTemps(c)}, std::pair{"mast", pqMast(c)},
                              std::pair{"turbines", "read_csv(" + sqlPath(c.files.turbinesCsv) + ")"}}) {
        EDA_RETURN_IF_ERROR(executeStatement(*c.conn, std::string("CREATE OR REPLACE TABLE ") + name + " AS SELECT * FROM " + scan));
    }
    return executeStatement(*c.conn, "CHECKPOINT");
}

Status linkViews(BenchContext& c) {
    EDA_RETURN_IF_ERROR(executeStatement(*c.conn, "CREATE OR REPLACE VIEW v_pq AS SELECT * FROM " + pq(c)));
    return executeStatement(*c.conn, "CREATE OR REPLACE VIEW v_csv AS SELECT * FROM " + csv(c));
}

Status setupAll(BenchContext& c) {
    EDA_RETURN_IF_ERROR(importTables(c));
    return linkViews(c);
}

const std::string kChecksumCols =
    "count(*)::BIGINT, sum(round(wind_speed * 1000))::BIGINT, count(power_kw)::BIGINT, "
    "sum(round(power_kw * 1000))::BIGINT, sum(turbine_id)::BIGINT, sum(epoch_ms(ts) // 1000)::BIGINT";
const std::string kFilter = " WHERE wind_speed BETWEEN 10 AND 12 AND turbine_id <= 5 AND status_code = 0";
const std::string kFilterCols = "count(*)::BIGINT, sum(round(power_kw * 1000))::BIGINT";
const std::string kAggDaily =
    "SELECT count(*)::BIGINT, sum(n)::BIGINT, sum(round(mx * 1000))::BIGINT FROM (SELECT turbine_id, date_trunc('day', ts) d, "
    "count(*) n, avg(wind_speed) a, min(power_kw) mn, max(power_kw) mx, stddev_samp(power_kw) sd FROM scada GROUP BY ALL)";

std::string joinExact(const std::string& s, const std::string& t) {
    return "SELECT count(*)::BIGINT, count(t.gearbox_temp)::BIGINT, sum(round(t.gearbox_temp * 1000))::BIGINT FROM " + s +
           " s LEFT JOIN " + t + " t USING (ts, turbine_id)";
}
std::string asofJoin(const std::string& s, const std::string& m) {
    return "SELECT count(*)::BIGINT, count(*) FILTER (WHERE s.ts - m.mast_ts <= INTERVAL 10 MINUTE)::BIGINT, "
           "sum(epoch(s.ts - m.mast_ts)) FILTER (WHERE s.ts - m.mast_ts <= INTERVAL 10 MINUTE)::BIGINT FROM " + s +
           " s ASOF LEFT JOIN " + m + " m ON s.ts >= m.mast_ts";
}

DatasetInfo pageDataset(const std::string& relation, StorageMode mode, std::uint64_t rows) {
    DatasetInfo d;
    d.relation = relation;
    d.name = relation;
    d.mode = mode;
    d.rowCount = rows;
    d.columns.resize(10);
    return d;
}

enum class PagePos { Start, Middle, End };
std::uint64_t pageOffset(std::uint64_t rows, PagePos pos) {
    switch (pos) {
        case PagePos::Start: return 0;
        case PagePos::Middle: return rows / 2;
        case PagePos::End: return rows > 256 ? rows - 256 : 0;
    }
    return 0;
}

Result<Measurement> page(BenchContext& c, const std::string& rel, StorageMode mode, PagePos pos, PageStrategy strat) {
    const std::uint64_t off = pageOffset(c.rows, pos);
    EDA_ASSIGN_OR_RETURN(PreviewPage p, fetchPreviewPage(*c.conn, pageDataset(rel, mode, c.rows), off, 256, {}, strat));
    if (p.rowCount == 0) return Status(ErrorCode::Internal, "empty page");
    // First row's timestamp and turbine: identical for every strategy if paging is correct.
    return Measurement{p.cell(0, 0) + "|" + p.cell(0, 1) + "|rows=" + std::to_string(p.rowCount), p.rowCount, 0};
}

Result<Measurement> cancelLatency(BenchContext& c, const std::string& sql) {
    CancellationToken token;
    ExecuteOptions opts;
    opts.token = &token;
    std::atomic<double> cancelAtMs{-1.0};
    Stopwatch sw;
    std::thread canceller([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        cancelAtMs = sw.elapsedMs();
        token.requestCancel();
    });
    auto r = execute(*c.conn, sql, opts);
    const double end = sw.elapsedMs();
    canceller.join();
    if (r.isOk()) return Status(ErrorCode::Internal, "query finished before cancellation; use a larger dataset");
    if (!r.status().isCancelled()) return r.status();
    Measurement m{"cancelled", 0, 0};
    m.reportedMs = end - cancelAtMs.load();
    return m;
}

Result<Measurement> nativeFetch3(BenchContext& c) {
    EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(*c.conn, "SELECT wind_speed, power_kw, rotor_rpm FROM scada"));
    long double sums[3] = {0, 0, 0};
    std::uint64_t rows = 0;
    for (;;) {
        EDA_ASSIGN_OR_RETURN(DataChunk ch, qr.fetchChunk());
        if (!ch.valid()) break;
        const auto n = ch.size();
        rows += n;
        for (int col = 0; col < 3; ++col) {
            duckdb_vector v = ch.vector(col);
            const auto* d = static_cast<const double*>(duckdb_vector_get_data(v));
            uint64_t* valid = duckdb_vector_get_validity(v);
            for (std::uint64_t i = 0; i < n; ++i)
                if (!valid || duckdb_validity_row_is_valid(valid, i)) sums[col] += d[i];
        }
    }
    return Measurement{std::to_string(std::llround(sums[0])) + "|" + std::to_string(std::llround(sums[1])) + "|" +
                           std::to_string(std::llround(sums[2])),
                       rows, rows * 24};
}

Result<Measurement> arrowFetch3(BenchContext& c) {
    long double sums[3] = {0, 0, 0};
    std::uint64_t rows = 0;
    // Same materialized result as nativeFetch3; the only difference is the Arrow conversion.
    EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(*c.conn, "SELECT wind_speed, power_kw, rotor_rpm FROM scada"));
    auto st = forEachArrowBatch(qr, nullptr,
                                 [&](const std::shared_ptr<arrow::RecordBatch>& b) {
                                     rows += b->num_rows();
                                     for (int col = 0; col < 3; ++col) {
                                         const auto& a = static_cast<const arrow::DoubleArray&>(*b->column(col));
                                         const double* d = a.raw_values();
                                         for (std::int64_t i = 0; i < a.length(); ++i)
                                             if (a.IsValid(i)) sums[col] += d[i];
                                     }
                                     return Status::ok();
                                 });
    if (!st.isOk()) return st.status();
    return Measurement{std::to_string(std::llround(sums[0])) + "|" + std::to_string(std::llround(sums[1])) + "|" +
                           std::to_string(std::llround(sums[2])),
                       rows, rows * 24};
}

Status dropIfExists(BenchContext& c, const char* table) {
    return executeStatement(*c.conn, std::string("DROP TABLE IF EXISTS ") + table);
}

std::vector<Scenario> build() {
    std::vector<Scenario> s;
    auto add = [&](Scenario sc) { s.push_back(std::move(sc)); };

    // ---- load (dataset loading into the workspace) ----
    add({"load_csv_to_table", "load", "CREATE TABLE AS SELECT * FROM read_csv (type sniffing + parse + compress)", true, 0, "",
         nullptr, [](BenchContext& c) -> Result<Measurement> { EDA_RETURN_IF_ERROR(executeStatement(*c.conn, "CREATE TABLE imp AS SELECT * FROM " + csv(c)));
             return query(c, "SELECT count(*) FROM imp", c.rows, fileBytes(c.files.scadaCsv)); },
         [](BenchContext& c) { return dropIfExists(c, "imp"); }});
    add({"load_parquet_to_table", "load", "CREATE TABLE AS SELECT * FROM read_parquet", true, 0, "",
         nullptr, [](BenchContext& c) -> Result<Measurement> { EDA_RETURN_IF_ERROR(executeStatement(*c.conn, "CREATE TABLE imp AS SELECT * FROM " + pq(c)));
             return query(c, "SELECT count(*) FROM imp", c.rows, fileBytes(c.files.scadaParquet)); },
         [](BenchContext& c) { return dropIfExists(c, "imp"); }});

    // ---- full scans (all 6 checksum columns; correctness cross-check across formats) ----
    add({"scan_csv_checksum", "scan", "Full scan of CSV computing integer checksums", true, 0, "scada_checksum", nullptr,
         [](BenchContext& c) { return query(c, "SELECT " + kChecksumCols + " FROM " + csv(c), c.rows, fileBytes(c.files.scadaCsv)); }, nullptr});
    add({"scan_parquet_checksum", "scan", "Full scan of Parquet computing integer checksums", true, 0, "scada_checksum", nullptr,
         [](BenchContext& c) { return query(c, "SELECT " + kChecksumCols + " FROM " + pq(c), c.rows, fileBytes(c.files.scadaParquet)); }, nullptr});
    add({"scan_table_checksum", "scan", "Full scan of imported DuckDB table computing integer checksums", true, 0, "scada_checksum",
         setupAll, [](BenchContext& c) { return query(c, "SELECT " + kChecksumCols + " FROM scada", c.rows); }, nullptr});

    // ---- column selection (projection pushdown: 2 of 10 columns) ----
    const std::string sel2 = "SELECT sum(round(wind_speed * 1000))::BIGINT, sum(round(power_kw * 1000))::BIGINT FROM ";
    add({"select2_csv", "select", "2 of 10 columns from CSV (parser still tokenizes every row)", false, 0, "select2", nullptr,
         [sel2](BenchContext& c) { return query(c, sel2 + csv(c), c.rows); }, nullptr});
    add({"select2_parquet", "select", "2 of 10 columns from Parquet (only 2 column chunks read)", true, 0, "select2", nullptr,
         [sel2](BenchContext& c) { return query(c, sel2 + pq(c), c.rows); }, nullptr});
    add({"select2_table", "select", "2 of 10 columns from imported table", true, 0, "select2", setupAll,
         [sel2](BenchContext& c) { return query(c, sel2 + "scada", c.rows); }, nullptr});

    // ---- filters ----
    add({"filter_parquet", "filter", "Range + IN + equality predicate pushed into Parquet scan", true, 0, "filter", nullptr,
         [](BenchContext& c) { return query(c, "SELECT " + kFilterCols + " FROM " + pq(c) + kFilter, c.rows); }, nullptr});
    add({"filter_table", "filter", "Same predicate on imported table", true, 0, "filter", setupAll,
         [](BenchContext& c) { return query(c, "SELECT " + kFilterCols + " FROM scada" + kFilter, c.rows); }, nullptr});
    add({"filter_table_ts_week", "filter", "One-week timestamp range (zone-map pruning on ts)", false, 0, "", setupAll,
         [](BenchContext& c) { return query(c, "SELECT count(*)::BIGINT, sum(round(power_kw*1000))::BIGINT FROM scada "
                                               "WHERE ts >= TIMESTAMP '2024-01-08' AND ts < TIMESTAMP '2024-01-15'", c.rows); }, nullptr});

    // ---- aggregation (with thread scaling) ----
    add({"agg_daily_turbine", "aggregate", "GROUP BY turbine, day: count/avg/min/max/stddev (default threads)", true, 0, "agg_daily",
         setupAll, [](BenchContext& c) { return query(c, kAggDaily, c.rows); }, nullptr});
    add({"agg_daily_turbine_t1", "aggregate", "Same aggregation, DuckDB threads=1", false, 1, "agg_daily", setupAll,
         [](BenchContext& c) { return query(c, kAggDaily, c.rows); }, nullptr});
    add({"agg_daily_turbine_t2", "aggregate", "Same aggregation, DuckDB threads=2", false, 2, "agg_daily", setupAll,
         [](BenchContext& c) { return query(c, kAggDaily, c.rows); }, nullptr});
    add({"agg_exact_median_turbine", "aggregate", "Exact median(power) per turbine (sort-heavy holistic aggregate)", false, 0, "",
         setupAll, [](BenchContext& c) { return query(c, "SELECT count(*)::BIGINT, sum(round(m*1000))::BIGINT FROM (SELECT turbine_id, "
                                                         "median(power_kw) m FROM scada GROUP BY ALL)", c.rows); }, nullptr});

    // ---- merging / joins ----
    add({"join_exact_table", "merge", "LEFT JOIN scada x temps on (ts, turbine_id) (5M x ~4.9M)", true, 0, "join_exact", setupAll,
         [](BenchContext& c) { return query(c, joinExact("scada", "temps"), c.rows); }, nullptr});
    add({"join_exact_parquet", "merge", "Same join directly on Parquet files", false, 0, "join_exact", nullptr,
         [](BenchContext& c) { return query(c, joinExact(pq(c), pqTemps(c)), c.rows); }, nullptr});
    add({"join_dim_group_model", "merge", "Join 50-row turbine dimension, GROUP BY model", false, 0, "", setupAll,
         [](BenchContext& c) { return query(c, "SELECT count(*)::BIGINT, sum(round(p*1000))::BIGINT FROM (SELECT d.model, avg(s.power_kw) p "
                                               "FROM scada s JOIN turbines d USING (turbine_id) GROUP BY ALL)", c.rows); }, nullptr});
    add({"asof_join_table", "merge", "ASOF LEFT JOIN scada -> irregular met mast, 10-min tolerance", true, 0, "asof", setupAll,
         [](BenchContext& c) { return query(c, asofJoin("scada", "mast"), c.rows); }, nullptr});
    add({"asof_join_parquet", "merge", "Same as-of join directly on Parquet files", false, 0, "asof", nullptr,
         [](BenchContext& c) { return query(c, asofJoin(pq(c), pqMast(c)), c.rows); }, nullptr});
    add({"merge_materialize", "merge", "Materialize scada+temps+mast(as-of)+dimension into a new table", false, 0, "", setupAll,
         [](BenchContext& c) -> Result<Measurement> {
             EDA_RETURN_IF_ERROR(executeStatement(*c.conn,
                 "CREATE TABLE merged AS SELECT s.*, t.gearbox_temp, t.generator_temp, m.mast_wind_speed, d.model "
                 "FROM scada s LEFT JOIN temps t USING (ts, turbine_id) ASOF LEFT JOIN mast m ON s.ts >= m.mast_ts "
                 "JOIN turbines d USING (turbine_id)"));
             return query(c, "SELECT count(*), count(gearbox_temp) FROM merged", c.rows);
         },
         [](BenchContext& c) { return dropIfExists(c, "merged"); }});
    add({"concat_parquet_2files", "merge", "Concatenate 2 Parquet files (union_by_name) and count by turbine", false, 0, "", nullptr,
         [](BenchContext& c) { return query(c, "SELECT count(*)::BIGINT, count(DISTINCT turbine_id)::BIGINT FROM read_parquet([" +
                                               sqlPath(c.files.scadaParquet) + "," + sqlPath(c.files.scadaParquet) + "], union_by_name=true)",
                                            2 * c.rows); }, nullptr});

    // ---- preview paging (what the grid does: 256 rows -> Arrow -> formatted strings) ----
    struct P { const char* id; const char* rel; StorageMode mode; PagePos pos; PageStrategy strat; bool quick; const char* key; const char* desc; };
    for (const P& p : {
             P{"page_table_rowid_start", "scada", StorageMode::Imported, PagePos::Start, PageStrategy::RowIdRange, false, "page_start", "rowid range, first page"},
             P{"page_table_rowid_middle", "scada", StorageMode::Imported, PagePos::Middle, PageStrategy::RowIdRange, true, "page_mid", "rowid range, middle page"},
             P{"page_table_rowid_end", "scada", StorageMode::Imported, PagePos::End, PageStrategy::RowIdRange, true, "page_end", "rowid range, last page"},
             P{"page_table_offset_end", "scada", StorageMode::Imported, PagePos::End, PageStrategy::LimitOffset, true, "page_end", "LIMIT/OFFSET on table, last page"},
             P{"page_parquet_view_start", "v_pq", StorageMode::Linked, PagePos::Start, PageStrategy::LimitOffset, false, "page_start", "linked Parquet view, first page"},
             P{"page_parquet_view_end", "v_pq", StorageMode::Linked, PagePos::End, PageStrategy::LimitOffset, true, "page_end", "linked Parquet view, last page"},
             P{"page_csv_view_middle", "v_csv", StorageMode::Linked, PagePos::Middle, PageStrategy::LimitOffset, false, "page_mid", "linked CSV view, middle page (re-parses file)"},
         }) {
        add({p.id, "preview", std::string("Preview 256 rows: ") + p.desc, p.quick, 0, p.key, setupAll,
             [p](BenchContext& c) { return page(c, p.rel, p.mode, p.pos, p.strat); }, nullptr});
    }

    // ---- Arrow interchange ----
    add({"arrow_ipc_export_table", "arrow", "Stream full table -> Arrow C Data Interface -> IPC file (uncompressed)", true, 0, "", setupAll,
         [](BenchContext& c) -> Result<Measurement> {
             const fs::path out = c.workDir / "bench_export.arrow";
             EDA_ASSIGN_OR_RETURN(IpcExportStats st, exportToIpcFile(*c.conn, StreamSource::table("scada"), out));
             return Measurement{"rows=" + std::to_string(st.rows), std::uint64_t(st.rows), st.fileBytes};
         },
         [](BenchContext& c) { std::error_code ec; fs::remove(c.workDir / "bench_export.arrow", ec); return Status::ok(); }});
    add({"fetch3_native_chunks", "arrow", "Read 3 DOUBLE columns via native DuckDB vectors (baseline)", true, 0, "fetch3", setupAll,
         nativeFetch3, nullptr});
    add({"fetch3_arrow_batches", "arrow", "Read the same 3 columns via Arrow record batches (conversion cost)", true, 0, "fetch3", setupAll,
         arrowFetch3, nullptr});
    add({"arrow_eigen_summary", "arrow", "wind_speed: DuckDB -> Arrow -> Eigen moments + SQL cross-check", false, 0, "", setupAll,
         [](BenchContext& c) -> Result<Measurement> {
             EDA_ASSIGN_OR_RETURN(analytics::ColumnSummaryReport r, analytics::summarizeColumn(*c.conn, "scada", "wind_speed"));
             if (r.maxRelativeDifference() > 1e-9) return Status(ErrorCode::Internal, "Eigen/DuckDB mismatch");
             return Measurement{"n=" + std::to_string(r.native.count), std::uint64_t(r.native.count), std::uint64_t(r.arrowBytes)};
         }, nullptr});

    // ---- data audit (AI week part 2): every category on the imported table; budget < 60 s at 5M rows, low-spec
    add({"audit_full", "audit", "Full data audit (11 categories, seeded 200K-row sample for pairwise scans)", false, 0, "", setupAll,
         [](BenchContext& c) -> Result<Measurement> {
             DatasetInfo d;
             d.name = "scada";
             d.relation = "scada";
             EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(*c.conn, "SELECT column_name, column_type FROM (DESCRIBE scada)"));
             for (;;) {
                 EDA_ASSIGN_OR_RETURN(DataChunk ch, qr.fetchChunk());
                 if (!ch.valid()) break;
                 auto* n = static_cast<duckdb_string_t*>(duckdb_vector_get_data(ch.vector(0)));
                 auto* t = static_cast<duckdb_string_t*>(duckdb_vector_get_data(ch.vector(1)));
                 for (std::uint64_t r = 0; r < ch.size(); ++r)
                     d.columns.push_back({std::string(duckdb_string_t_data(&n[r]), duckdb_string_t_length(n[r])),
                                          std::string(duckdb_string_t_data(&t[r]), duckdb_string_t_length(t[r]))});
             }
             d.rowCount = c.rows;
             EDA_ASSIGN_OR_RETURN(analytics::audit::Result r, analytics::audit::run(*c.conn, d));
             if (!r.complete) return Status(ErrorCode::Internal, "audit incomplete");
             for (const auto& [step, ms] : r.stepMs) std::fprintf(stderr, "[audit] %s %.0f ms\n", step.c_str(), ms);
             return Measurement{"findings=" + std::to_string(r.findings.size()) + " health=" + std::to_string(int(r.healthScore)), c.rows, 0};
         }, nullptr});

    // ---- cancellation latency (reported time = cancel request -> query returned) ----
    // The cross-join multiplier keeps the work at ~200M tuples for every row count, so the query is
    // still running when the cancel arrives (a fixed range(20) finished in < 250 ms at 100K rows).
    add({"cancel_csv_distinct", "cancel", "Cancel COUNT(DISTINCT 4 cols) over CSV 250 ms after start", true, 0, "", nullptr,
         [](BenchContext& c) {
             const std::uint64_t mult = std::max<std::uint64_t>(20, 200000000ull / std::max<std::uint64_t>(1, c.rows));
             return cancelLatency(c, "SELECT count(DISTINCT (ts, turbine_id, wind_speed, power_kw)) FROM " + csv(c) +
                                         ", range(" + std::to_string(mult) + ") r");
         }, nullptr});
    add({"cancel_table_window_sort", "cancel", "Cancel a full-table window sort 250 ms after start", false, 0, "", setupAll,
         [](BenchContext& c) { return cancelLatency(c, "SELECT max(r) FROM (SELECT row_number() OVER (ORDER BY wind_speed, power_kw, ts) r "
                                                       "FROM scada, range(10) x)"); }, nullptr});
    return s;
}

}  // namespace

const std::vector<Scenario>& allScenarios() {
    static const std::vector<Scenario> s = build();
    return s;
}

}  // namespace eda::bench
