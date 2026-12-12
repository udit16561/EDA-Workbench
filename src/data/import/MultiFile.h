#pragma once
// v1.0 item 2: several files with (nearly) the same schema -> one dataset (import.union step).
// Typical case: one CSV per turbine. Columns are matched by name (DuckDB union_by_name); a file
// without a column gets NULLs there. A `source` column holds each row's file name without the
// extension, so the file can serve as the turbine / entity column. Before importing, the schemas
// are compared per file and every difference becomes a warning (schema diff). Qt-free; run the
// functions that take a Connection inside a job.

#include <filesystem>
#include <string>
#include <vector>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/duckdb/DuckDb.h"

namespace eda::data {

// CSV/TSV/TXT and Parquet files directly in `dir` (not recursive), sorted by name. Hidden files,
// temp files ("~$...") and other types are skipped. NotFound if `dir` is not a folder.
Result<std::vector<std::filesystem::path>> listDataFiles(const std::filesystem::path& dir);

struct SchemaDiff {
    std::vector<std::filesystem::path> files;
    std::vector<std::vector<ColumnInfo>> fileColumns;  // per file, as DuckDB detects it
    std::vector<ColumnInfo> unionColumns;              // first-seen order; type = the first file's type
    struct Missing {
        std::string column;
        std::vector<std::string> files;  // file names that lack the column
    };
    std::vector<Missing> missing;
    struct TypeConflict {
        std::string column;
        std::vector<std::string> types;  // distinct types, first-seen order
    };
    std::vector<TypeConflict> typeConflicts;
    bool identical() const { return missing.empty() && typeConflicts.empty(); }
    // One sentence per difference, for the Problems panel.
    std::vector<std::string> warnings() const;
};

// All files must have the same format (all CSV-family or all Parquet); at least one file.
Result<SourceFormat> commonFormat(const std::vector<std::filesystem::path>& files);

// Reads each file's schema (DuckDB sniffing; no full scan) and compares them.
Result<SchemaDiff> diffSchemas(Connection& conn, const std::vector<std::filesystem::path>& files, const ExecuteOptions& exec = {});

// The source column's name: `wanted`, or wanted_2, wanted_3, ... if the files already have it.
std::string sourceColumnName(const SchemaDiff& diff, const std::string& wanted = "source");

// SELECT of the union: every column by name, plus `sourceColumn` (file name without extension)
// as the first column. Rows keep file order, files in the given order.
Result<std::string> unionSelectSql(const std::vector<std::filesystem::path>& files, const std::string& sourceColumn);

}  // namespace eda::data
