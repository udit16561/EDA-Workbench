#pragma once

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "core/Status.h"
#include "data/duckdb/DuckDb.h"
#include "data/import/CsvImport.h"

namespace eda::data {

enum class SourceFormat { Csv, Parquet, Json, Database, Documents, Log };
const char* toString(SourceFormat f) noexcept;

// Linked: a DuckDB VIEW over the source file (no copy; every query re-reads the file).
// Imported: CREATE TABLE AS SELECT into the workspace database (one scan at import;
//           afterwards compressed, buffer-managed, random-access by rowid).
enum class StorageMode { Linked, Imported };
const char* toString(StorageMode m) noexcept;

struct ColumnInfo {
    std::string name;
    std::string type;  // DuckDB SQL type name
};

struct DatasetInfo {
    int id = 0;
    std::string name;      // display name (file stem by default)
    std::string relation;  // quoted SQL identifier of the view/table
    std::filesystem::path source;
    SourceFormat format = SourceFormat::Csv;
    StorageMode mode = StorageMode::Imported;
    std::uint64_t rowCount = 0;
    std::vector<ColumnInfo> columns;
    std::uint64_t sourceBytes = 0;
    std::string sourceModifiedUtc;
    // Metadata fingerprint = FNV-1a(path | size | mtime). Detects changed/replaced
    // sources cheaply; it is NOT a content hash (content hashing is Phase 1).
    std::string fingerprint;
    double importMs = 0.0;
    // CSV imported with a spec (import wizard): per typed column, values that did not convert (now NULL).
    std::vector<CsvConversionIssue> conversionIssues;
};

struct ImportOptions {
    StorageMode mode = StorageMode::Imported;
    std::string displayName;  // empty = file stem
    // CSV only: the reviewed dialect and column plan from the import wizard. Without it DuckDB
    // auto-detects (Phase 0 behaviour).
    std::optional<CsvImportSpec> csv;
};

Result<SourceFormat> detectFormat(const std::filesystem::path& path);

// Thread-safe registry of datasets known to the current workspace session.
// Source files are only ever read; nothing here writes to a source path.
class DatasetCatalog {
public:
    Result<DatasetInfo> importFile(Connection& conn, const std::filesystem::path& path, const ImportOptions& options,
                                   const ExecuteOptions& exec = {});
    Status drop(Connection& conn, int id);
    // A new dataset version computed from another (recipe step output): CREATE TABLE AS `selectSql`.
    // The new dataset keeps the base's source and format; the base is unchanged.
    Result<DatasetInfo> createDerived(Connection& conn, const DatasetInfo& base, const std::string& name,
                                      const std::string& selectSql, const ExecuteOptions& exec = {});

    std::vector<DatasetInfo> list() const;
    std::optional<DatasetInfo> get(int id) const;

private:
    mutable std::mutex mutex_;
    std::vector<DatasetInfo> datasets_;
    int nextId_ = 1;
};

// Builds the table-function call reading a source file, e.g. read_csv('C:/x.csv').
std::string sourceScanSql(const std::filesystem::path& path, SourceFormat format);

}  // namespace eda::data
