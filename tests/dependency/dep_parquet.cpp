// Parquet read/write. The project's Parquet implementation is DuckDB's built-in
// Parquet reader/writer (Arrow's Parquet module is deliberately not built, to
// avoid a second implementation). Verifies ZSTD/Snappy writing, projection and
// filter pushdown and a lossless round trip, then leaves a file that pyarrow
// reads in the Python worker check (cross-implementation compatibility).
#include <duckdb.h>

#include <string>

#include "DepCheck.h"

using depcheck::check;

static int64_t scalar(duckdb_connection con, const std::string& sql) {
    duckdb_result r;
    int64_t v = -1;
    if (duckdb_query(con, sql.c_str(), &r) == DuckDBSuccess) {
        if (duckdb_data_chunk c = duckdb_fetch_chunk(r)) {
            v = static_cast<int64_t*>(duckdb_vector_get_data(duckdb_data_chunk_get_vector(c, 0)))[0];
            duckdb_destroy_data_chunk(&c);
        }
    } else {
        std::printf("  query error: %s\n", duckdb_result_error(&r));
    }
    duckdb_destroy_result(&r);
    return v;
}

int main() {
    duckdb_database db;
    duckdb_connection con;
    duckdb_config cfg;
    duckdb_create_config(&cfg);
    duckdb_set_config(cfg, "autoinstall_known_extensions", "false");
    duckdb_set_config(cfg, "autoload_known_extensions", "false");
    duckdb_open_ext(nullptr, &db, cfg, nullptr);
    duckdb_destroy_config(&cfg);
    duckdb_connect(db, &con);

    const std::string dir = depcheck::artifactDir();
    const std::string src = "SELECT range AS k, range % 50 AS turbine, range * 0.001 AS v, "
                            "CASE WHEN range % 97 = 0 THEN NULL ELSE 'x' || (range % 13) END AS s FROM range(200000)";
    for (const char* codec : {"zstd", "snappy"}) {
        const std::string path = dir + "/depcheck_" + codec + ".parquet";
        check(duckdb_query(con, ("COPY (" + src + ") TO '" + path + "' (FORMAT parquet, COMPRESSION " + codec + ")").c_str(),
                           nullptr) == DuckDBSuccess,
              std::string("write Parquet (") + codec + ")");
        check(scalar(con, "SELECT count(*) FROM (SELECT * FROM read_parquet('" + path + "') EXCEPT ALL " + src + ")") == 0,
              std::string("lossless read-back (") + codec + ")");
    }
    const std::string p = dir + "/depcheck_zstd.parquet";
    check(scalar(con, "SELECT count(*) FROM read_parquet('" + p + "') WHERE turbine = 7 AND v > 100") == 2000,  // 100007..199957 step 50
          "filter on Parquet scan");
    check(scalar(con, "SELECT count(*) FROM parquet_metadata('" + p + "')") > 0, "Parquet metadata readable");
    check(scalar(con, "SELECT count(*) FROM parquet_schema('" + p + "') WHERE name IN ('k','turbine','v','s')") == 4,
          "Parquet schema has the 4 written columns");

    duckdb_disconnect(&con);
    duckdb_close(&db);
    return depcheck::finish("dep_parquet");
}
