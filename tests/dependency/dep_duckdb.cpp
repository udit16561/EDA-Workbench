// DuckDB C API: library loads, version matches the pin, queries run, built-in
// Parquet/ICU are available WITHOUT network extension downloads.
#include <duckdb.h>

#include <cstring>
#include <string>

#include "DepCheck.h"

using depcheck::check;

static std::string scalarString(duckdb_connection con, const char* sql) {
    duckdb_result res;
    std::string out = "<error>";
    if (duckdb_query(con, sql, &res) == DuckDBSuccess) {
        duckdb_data_chunk chunk = duckdb_fetch_chunk(res);
        if (chunk) {
            duckdb_vector v = duckdb_data_chunk_get_vector(chunk, 0);
            auto* s = static_cast<duckdb_string_t*>(duckdb_vector_get_data(v));
            uint64_t* valid = duckdb_vector_get_validity(v);
            out = (valid && !duckdb_validity_row_is_valid(valid, 0)) ? "NULL"
                                                                     : std::string(duckdb_string_t_data(s), duckdb_string_t_length(*s));
            duckdb_destroy_data_chunk(&chunk);
        }
    } else {
        out = std::string("<error: ") + duckdb_result_error(&res) + ">";
    }
    duckdb_destroy_result(&res);
    return out;
}

int main() {
    const std::string version = duckdb_library_version();
    std::printf("DuckDB library version: %s\n", version.c_str());
    check(version == "v1.5.6", "library version is the pinned v1.5.6");

    duckdb_config cfg;
    duckdb_create_config(&cfg);
    // Prove that nothing is fetched from the internet: autoinstall/autoload off.
    check(duckdb_set_config(cfg, "autoinstall_known_extensions", "false") == DuckDBSuccess, "autoinstall disabled");
    check(duckdb_set_config(cfg, "autoload_known_extensions", "false") == DuckDBSuccess, "autoload disabled");
    duckdb_database db;
    char* err = nullptr;
    const bool opened = duckdb_open_ext(":memory:", &db, cfg, &err) == DuckDBSuccess;
    duckdb_destroy_config(&cfg);
    check(opened, std::string("in-memory database opens") + (err ? std::string(": ") + err : ""));
    if (!opened) return depcheck::finish("dep_duckdb");
    duckdb_connection con;
    check(duckdb_connect(db, &con) == DuckDBSuccess, "connection opens");

    check(scalarString(con, "SELECT (40 + 2)::VARCHAR") == "42", "arithmetic query");
    for (const char* ext : {"parquet", "icu", "json"}) {
        const bool required = std::strcmp(ext, "json") != 0;  // json is informational only
        const std::string q = std::string("SELECT loaded::VARCHAR || '/' || install_mode FROM duckdb_extensions() WHERE extension_name = '") + ext + "'";
        const std::string r = scalarString(con, q.c_str());
        std::printf("  extension %-8s loaded/install_mode = %s\n", ext, r.c_str());
        if (required) check(r.rfind("true/", 0) == 0, std::string("extension '") + ext + "' is built in and loaded");
    }
    check(scalarString(con, "SELECT strftime(TIMESTAMPTZ '2024-03-31 00:30:00+00' AT TIME ZONE 'Europe/Berlin', '%H:%M')") == "01:30",
          "ICU time-zone conversion (Europe/Berlin, DST start night)");

    duckdb_disconnect(&con);
    duckdb_close(&db);
    return depcheck::finish("dep_duckdb");
}
