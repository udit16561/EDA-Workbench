// DuckDB <-> Arrow interoperability through the Arrow C Data Interface, using
// only stable DuckDB C API functions (v1.5.6):
//   DuckDB -> Arrow: duckdb_to_arrow_schema + duckdb_data_chunk_to_arrow -> arrow::Import*
//   Arrow -> DuckDB: arrow::Export* -> duckdb_schema_from_arrow + duckdb_data_chunk_from_arrow -> appender
// Also writes an Arrow IPC file for the Python worker check (EDA_DEPCHECK_OUT).
#include <arrow/api.h>
#include <arrow/c/abi.h>
#include <arrow/c/bridge.h>
#include <arrow/io/file.h>
#include <arrow/ipc/writer.h>
#include <duckdb.h>

#include <vector>

#include "DepCheck.h"

using depcheck::check;

namespace {
bool noError(duckdb_error_data e, const char* what) {
    if (!e) return true;
    const bool has = duckdb_error_data_has_error(e);
    if (has) std::printf("  %s: %s\n", what, duckdb_error_data_message(e));
    duckdb_destroy_error_data(&e);
    return !has;
}
}  // namespace

int main() {
    duckdb_database db;
    duckdb_connection con;
    duckdb_open(nullptr, &db);
    duckdb_connect(db, &con);

    // ---- DuckDB -> Arrow ---------------------------------------------------
    duckdb_result res;
    check(duckdb_query(con, "SELECT range AS k, range * 0.25 AS v, 'id' || range AS s, "
                            "TIMESTAMP '2024-01-01' + INTERVAL (range) MINUTE AS ts FROM range(10000)", &res) == DuckDBSuccess,
          "source query runs");
    duckdb_arrow_options aopts = duckdb_result_get_arrow_options(&res);
    const idx_t ncol = duckdb_column_count(&res);
    std::vector<duckdb_logical_type> types(ncol);
    std::vector<const char*> names(ncol);
    for (idx_t i = 0; i < ncol; ++i) {
        types[i] = duckdb_column_logical_type(&res, i);
        names[i] = duckdb_column_name(&res, i);
    }
    ArrowSchema cSchema{};
    const bool schemaOk = noError(duckdb_to_arrow_schema(aopts, types.data(), names.data(), ncol, &cSchema), "to_arrow_schema");
    for (auto& t : types) duckdb_destroy_logical_type(&t);
    check(schemaOk, "duckdb_to_arrow_schema");
    auto schema = *arrow::ImportSchema(&cSchema);
    std::printf("  Arrow schema: %s\n", schema->ToString().c_str());

    std::vector<std::shared_ptr<arrow::RecordBatch>> batches;
    while (duckdb_data_chunk chunk = duckdb_fetch_chunk(res)) {
        ArrowArray cArr{};
        if (noError(duckdb_data_chunk_to_arrow(aopts, chunk, &cArr), "chunk_to_arrow"))
            batches.push_back(*arrow::ImportRecordBatch(&cArr, schema));
        duckdb_destroy_data_chunk(&chunk);
    }
    duckdb_destroy_arrow_options(&aopts);
    duckdb_destroy_result(&res);
    auto table = *arrow::Table::FromRecordBatches(schema, batches);
    check(table->num_rows() == 10000 && table->ValidateFull().ok(), "10000 rows imported into a valid Arrow table");

    // ---- Arrow -> DuckDB ---------------------------------------------------
    check(duckdb_query(con, "CREATE TABLE back (k BIGINT, v DOUBLE, s VARCHAR, ts TIMESTAMP)", nullptr) == DuckDBSuccess,
          "target table created");
    duckdb_appender app;
    duckdb_appender_create(con, nullptr, "back", &app);
    arrow::TableBatchReader rdr(*table);
    std::shared_ptr<arrow::RecordBatch> b;
    bool appendOk = true;
    while (rdr.ReadNext(&b).ok() && b) {
        ArrowArray outArr{};
        ArrowSchema outSchema{};
        appendOk &= arrow::ExportRecordBatch(*b, &outArr, &outSchema).ok();
        duckdb_arrow_converted_schema conv = nullptr;
        appendOk &= noError(duckdb_schema_from_arrow(con, &outSchema, &conv), "schema_from_arrow");
        outSchema.release(&outSchema);
        duckdb_data_chunk chunk = nullptr;
        appendOk &= noError(duckdb_data_chunk_from_arrow(con, &outArr, conv, &chunk), "chunk_from_arrow");
        appendOk &= duckdb_append_data_chunk(app, chunk) == DuckDBSuccess;
        duckdb_destroy_data_chunk(&chunk);
        duckdb_destroy_arrow_converted_schema(&conv);
    }
    appendOk &= duckdb_appender_close(app) == DuckDBSuccess;
    duckdb_appender_destroy(&app);
    check(appendOk, "Arrow batches converted to DuckDB chunks and appended");

    duckdb_result cmp;
    duckdb_query(con, "SELECT count(*) FROM (SELECT * FROM back EXCEPT ALL SELECT range, range * 0.25, 'id' || range, "
                      "TIMESTAMP '2024-01-01' + INTERVAL (range) MINUTE FROM range(10000))", &cmp);
    duckdb_data_chunk c = duckdb_fetch_chunk(cmp);
    const int64_t diff = c ? static_cast<int64_t*>(duckdb_vector_get_data(duckdb_data_chunk_get_vector(c, 0)))[0] : -1;
    if (c) duckdb_destroy_data_chunk(&c);
    duckdb_destroy_result(&cmp);
    check(diff == 0, "round trip DuckDB -> Arrow -> DuckDB is lossless (EXCEPT ALL = 0 rows)");

    // ---- Artifact for the Python worker check -----------------------------------
    const std::string out = depcheck::artifactDir() + "/depcheck_native.arrow";
    auto file = arrow::io::FileOutputStream::Open(out);
    bool ipcOk = file.ok();
    if (ipcOk) {
        auto w = arrow::ipc::MakeFileWriter(*file, schema);
        ipcOk = w.ok() && (*w)->WriteTable(*table).ok() && (*w)->Close().ok() && (*file)->Close().ok();
    }
    check(ipcOk, "Arrow IPC file written for the Python worker: " + out);

    duckdb_disconnect(&con);
    duckdb_close(&db);
    return depcheck::finish("dep_arrow_duckdb");
}
