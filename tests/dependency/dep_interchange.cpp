// Native <-> Python data-integrity check for Arrow IPC and Parquet.
//
//   dep_interchange write <dir>    native side writes interchange_native.{arrow,parquet}
//   dep_interchange verify <dir>   native side verifies interchange_py.{arrow,parquet} written by pyarrow
//
// Shared deterministic spec (also implemented in python_worker/tests/test_interchange.py),
// N = 1,000,000 rows, i = 0..N-1, column order exactly:
//   i64   int64      i
//   f64   double     i * 0.25, NULL when i % 7 == 0
//   s     utf8       'row-<i>', 'ü✓-<i>' when i % 5 == 0, NULL when i % 11 == 0
//   ts    timestamp[us] (naive)   2024-01-01 00:00:00 + i seconds
//   tstz  timestamp[us, UTC]      same instant, time-zone aware
//   d     date32     2024-01-01 + (i % 366) days
//   b     bool       i % 3 == 0
#include <arrow/api.h>
#include <arrow/c/abi.h>
#include <arrow/c/bridge.h>
#include <arrow/io/file.h>
#include <arrow/ipc/reader.h>
#include <arrow/ipc/writer.h>
#include <duckdb.h>

#include <chrono>
#include <cstring>
#include <string>
#include <vector>

#include "DepCheck.h"

using depcheck::check;

namespace {

constexpr int64_t N = 1000000;
constexpr int64_t kBaseMicros = 1704067200LL * 1000000LL;  // 2024-01-01T00:00:00Z
constexpr int32_t kBaseDays = 19723;                        // 2024-01-01 as days since epoch

const char* kSpecSql =
    "SELECT i::BIGINT AS i64, "
    "CASE WHEN i % 7 = 0 THEN NULL ELSE i * 0.25 END::DOUBLE AS f64, "
    "CASE WHEN i % 11 = 0 THEN NULL WHEN i % 5 = 0 THEN 'ü✓-' || i ELSE 'row-' || i END AS s, "
    "TIMESTAMP '2024-01-01 00:00:00' + to_seconds(i) AS ts, "
    "(TIMESTAMP '2024-01-01 00:00:00' + to_seconds(i))::TIMESTAMPTZ AS tstz, "
    "(DATE '2024-01-01' + (i % 366)::INTEGER) AS d, "
    "(i % 3 = 0) AS b FROM range(1000000) r(i)";

std::string expectedString(int64_t i) {
    if (i % 11 == 0) return {};
    return (i % 5 == 0 ? std::string("ü✓-") : std::string("row-")) + std::to_string(i);
}

std::string utf8(const std::string& dir, const char* name) { return dir + "/" + name; }

// Verifies an Arrow table against the spec, value by value.
bool verifyTable(const arrow::Table& t, const std::string& what) {
    const std::vector<std::string> names = {"i64", "f64", "s", "ts", "tstz", "d", "b"};
    bool ok = t.num_rows() == N && t.num_columns() == 7;
    for (int c = 0; ok && c < 7; ++c) ok = t.field(c)->name() == names[size_t(c)];
    check(ok, what + ": 1,000,000 rows and column order i64,f64,s,ts,tstz,d,b");
    if (!ok) return false;

    const auto& sch = *t.schema();
    const auto& ts = static_cast<const arrow::TimestampType&>(*sch.field(3)->type());
    const auto& tz = static_cast<const arrow::TimestampType&>(*sch.field(4)->type());
    const bool types = sch.field(0)->type()->id() == arrow::Type::INT64 && sch.field(1)->type()->id() == arrow::Type::DOUBLE &&
                       (sch.field(2)->type()->id() == arrow::Type::STRING || sch.field(2)->type()->id() == arrow::Type::LARGE_STRING) &&
                       ts.unit() == arrow::TimeUnit::MICRO && ts.timezone().empty() && tz.unit() == arrow::TimeUnit::MICRO &&
                       tz.timezone() == "UTC" && sch.field(5)->type()->id() == arrow::Type::DATE32 &&
                       sch.field(6)->type()->id() == arrow::Type::BOOL;
    check(types, what + ": types int64,double,utf8,timestamp[us],timestamp[us,UTC],date32,bool (got " + sch.ToString(false) + ")");
    if (!types) return false;

    auto flat = t.CombineChunks();
    if (!flat.ok()) return false;
    const auto& T = **flat;
    const auto& c0 = static_cast<const arrow::Int64Array&>(*T.column(0)->chunk(0));
    const auto& c1 = static_cast<const arrow::DoubleArray&>(*T.column(1)->chunk(0));
    const auto& c3 = static_cast<const arrow::TimestampArray&>(*T.column(3)->chunk(0));
    const auto& c4 = static_cast<const arrow::TimestampArray&>(*T.column(4)->chunk(0));
    const auto& c5 = static_cast<const arrow::Date32Array&>(*T.column(5)->chunk(0));
    const auto& c6 = static_cast<const arrow::BooleanArray&>(*T.column(6)->chunk(0));
    const auto col2 = T.column(2)->chunk(0);
    int64_t bad = 0, nullMismatch = 0;
    for (int64_t i = 0; i < N; ++i) {
        if (c0.IsNull(i) || c0.Value(i) != i) ++bad;
        const bool fNull = i % 7 == 0;
        if (c1.IsNull(i) != fNull) ++nullMismatch;
        else if (!fNull && c1.Value(i) != double(i) * 0.25) ++bad;
        const std::string es = expectedString(i);
        const bool sNull = i % 11 == 0;
        if (col2->IsNull(i) != sNull) ++nullMismatch;
        else if (!sNull) {
            std::string_view got = col2->type_id() == arrow::Type::STRING
                                       ? static_cast<const arrow::StringArray&>(*col2).GetView(i)
                                       : static_cast<const arrow::LargeStringArray&>(*col2).GetView(i);
            if (got != es) ++bad;
        }
        const int64_t micros = kBaseMicros + i * 1000000LL;
        if (c3.Value(i) != micros || c4.Value(i) != micros) ++bad;
        if (c5.Value(i) != kBaseDays + int32_t(i % 366)) ++bad;
        if (c6.Value(i) != (i % 3 == 0)) ++bad;
    }
    check(nullMismatch == 0, what + ": NULL positions match (f64 every 7th, s every 11th) [" + std::to_string(nullMismatch) + " mismatches]");
    check(bad == 0, what + ": every value matches the spec [" + std::to_string(bad) + " mismatches]");
    return bad == 0 && nullMismatch == 0;
}

int64_t scalar(duckdb_connection con, const std::string& sql) {
    duckdb_result r;
    int64_t v = -1;
    if (duckdb_query(con, sql.c_str(), &r) == DuckDBSuccess) {
        if (duckdb_data_chunk c = duckdb_fetch_chunk(r)) {
            v = static_cast<int64_t*>(duckdb_vector_get_data(duckdb_data_chunk_get_vector(c, 0)))[0];
            duckdb_destroy_data_chunk(&c);
        }
    } else {
        std::printf("  SQL error: %s\n", duckdb_result_error(&r));
    }
    duckdb_destroy_result(&r);
    return v;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "write";
    const std::string dir = argc > 2 ? argv[2] : depcheck::artifactDir();
    duckdb_database db;
    duckdb_connection con;
    duckdb_open(nullptr, &db);
    duckdb_connect(db, &con);
    duckdb_query(con, "SET TimeZone = 'UTC'", nullptr);  // TIMESTAMPTZ exports as timestamp[us, tz=UTC]

    if (mode == "write") {
        const auto t0 = std::chrono::steady_clock::now();
        // Parquet via DuckDB.
        const std::string pq = utf8(dir, "interchange_native.parquet");
        check(duckdb_query(con, ("COPY (" + std::string(kSpecSql) + ") TO '" + pq + "' (FORMAT parquet)").c_str(), nullptr) ==
                  DuckDBSuccess, "native Parquet written: " + pq);
        // Arrow IPC via the DuckDB -> Arrow C Data Interface path.
        duckdb_result res;
        duckdb_query(con, kSpecSql, &res);
        duckdb_arrow_options ao = duckdb_result_get_arrow_options(&res);
        std::vector<duckdb_logical_type> types(7);
        std::vector<const char*> names(7);
        for (idx_t c = 0; c < 7; ++c) {
            types[c] = duckdb_column_logical_type(&res, c);
            names[c] = duckdb_column_name(&res, c);
        }
        ArrowSchema cs{};
        duckdb_error_data e = duckdb_to_arrow_schema(ao, types.data(), names.data(), 7, &cs);
        if (e) duckdb_destroy_error_data(&e);
        for (auto& t : types) duckdb_destroy_logical_type(&t);
        auto schema = *arrow::ImportSchema(&cs);
        std::vector<std::shared_ptr<arrow::RecordBatch>> batches;
        while (duckdb_data_chunk ch = duckdb_fetch_chunk(res)) {
            ArrowArray ca{};
            duckdb_error_data e2 = duckdb_data_chunk_to_arrow(ao, ch, &ca);
            if (e2) duckdb_destroy_error_data(&e2);
            batches.push_back(*arrow::ImportRecordBatch(&ca, schema));
            duckdb_destroy_data_chunk(&ch);
        }
        duckdb_destroy_arrow_options(&ao);
        duckdb_destroy_result(&res);
        auto table = *arrow::Table::FromRecordBatches(schema, batches);
        check(verifyTable(*table, "native table before writing"), "native table matches the spec");
        const std::string ipc = utf8(dir, "interchange_native.arrow");
        auto out = arrow::io::FileOutputStream::Open(ipc);
        bool ok = out.ok();
        if (ok) {
            auto w = arrow::ipc::MakeFileWriter(*out, schema);
            ok = w.ok() && (*w)->WriteTable(*table, 65536).ok() && (*w)->Close().ok() && (*out)->Close().ok();
        }
        check(ok, "native Arrow IPC written: " + ipc);
        std::printf("  write time %.0f ms\n",
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    } else {
        // Python-written IPC through Arrow C++.
        const std::string ipc = utf8(dir, "interchange_py.arrow");
        auto f = arrow::io::ReadableFile::Open(ipc);
        bool readable = f.ok();
        if (readable) {
            auto rdr = arrow::ipc::RecordBatchFileReader::Open(*f);
            readable = rdr.ok();
            if (readable) {
                auto t = (*rdr)->ToTable();
                readable = t.ok() && verifyTable(**t, "pyarrow IPC read by Arrow C++");
            }
        }
        check(readable, "Python-written Arrow IPC verified natively");
        // Python-written Parquet through DuckDB: types and values, checked in SQL.
        const std::string pq = utf8(dir, "interchange_py.parquet");
        const std::string src = "read_parquet('" + pq + "')";
        check(scalar(con, "SELECT count(*) FROM " + src) == N, "Python Parquet: 1,000,000 rows");
        check(scalar(con, "SELECT count(*) FROM (DESCRIBE SELECT * FROM " + src + ") WHERE "
                          "(column_name, column_type) IN (('i64','BIGINT'),('f64','DOUBLE'),('s','VARCHAR'),('ts','TIMESTAMP'),"
                          "('tstz','TIMESTAMP WITH TIME ZONE'),('d','DATE'),('b','BOOLEAN'))") == 7,
              "Python Parquet: DuckDB sees BIGINT, DOUBLE, VARCHAR, TIMESTAMP, TIMESTAMPTZ, DATE, BOOLEAN");
        check(scalar(con, "SELECT count(*) FROM (SELECT * FROM " + src + " EXCEPT ALL " + kSpecSql + ")") == 0 &&
                  scalar(con, "SELECT count(*) FROM (" + std::string(kSpecSql) + " EXCEPT ALL SELECT * FROM " + src + ")") == 0,
              "Python Parquet: identical multiset of rows to the native spec (EXCEPT ALL both ways = 0)");
        check(scalar(con, "SELECT count(*) FROM " + src + " WHERE epoch_us(tstz) <> epoch_us(ts::TIMESTAMPTZ)") == 0,
              "Python Parquet: tstz is the same UTC instant as naive ts");
    }
    duckdb_disconnect(&con);
    duckdb_close(&db);
    return depcheck::finish(("dep_interchange " + mode).c_str());
}
