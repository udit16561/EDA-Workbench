#pragma once
// Turns a detected (and user-reviewed) CSV dialect + column plan into DuckDB SQL that reads the
// file deterministically: auto-detection off, every column read as text, then converted with
// TRY_CAST / try_strptime per column. A value that does not convert becomes NULL and is
// counted (CsvConversionIssue), so no row is ever dropped and nothing fails half-way at row
// 600,000. The same spec is stored in the `import.csv` recipe step, so reopening a project
// replays exactly the same import (Phase 1 gate).

#include <cstdint>
#include <optional>
#include <filesystem>
#include <string>
#include <vector>

#include "data/duckdb/DuckDb.h"
#include "data/import/CsvSniffer.h"

namespace eda::data {

struct CsvColumnSpec {
    std::string name;  // final (clean) column name
    ColumnKind kind = ColumnKind::Text;
    std::string format;  // strptime format for Date / Timestamp / Time
    // Report layouts (Excel exports): the value is written only on the first row of a block; empty
    // cells below take the value above. Applied at import over the imported table's row order
    // (copy into project only).
    bool fillDown = false;
};

struct CsvImportSpec {
    CsvDialect dialect;
    std::vector<CsvColumnSpec> columns;  // in file order; must match the file's field count
};

CsvImportSpec specFromSniff(const CsvSniffResult& sniff);

// Columns checked by one query, that is, by one read of the file: the planning time of the query grows
// with the square of their number. `firstTyped` and `maxTyped` count the columns that are not text.
inline constexpr std::size_t kConversionCheckColumns = 1000;

// read_csv(...) with every column as VARCHAR (the raw text).
std::string csvScanSql(const std::filesystem::path& path, const CsvImportSpec& spec);
// The typed SELECT over csvScanSql.
std::string csvSelectSql(const std::filesystem::path& path, const CsvImportSpec& spec);
// One row: per typed column, the number of non-empty values that did not convert.
// Empty string when no column is typed.
std::string csvConversionCheckSql(const std::filesystem::path& path, const CsvImportSpec& spec, std::size_t firstTyped = 0,
                                  std::size_t maxTyped = kConversionCheckColumns);
// The conversion expression for one column over the raw text expression `raw`.
std::string conversionExpr(const std::string& raw, const CsvColumnSpec& col, const CsvDialect& dialect);

// The first `limit` rows exactly as the import will produce them, rendered as text
// (NULL = std::nullopt). For the wizard preview; run inside a job.
struct CsvPreview {
    std::vector<std::string> columns;
    std::vector<std::vector<std::optional<std::string>>> rows;
};
Result<CsvPreview> csvPreview(Connection& conn, const std::filesystem::path& path, const CsvImportSpec& spec, int limit,
                              const ExecuteOptions& exec = {});

// Fill-down candidates in a raw preview: columns whose first row has a value and whose later rows
// are (almost) all empty - a report column written only once. Needs at least `minRows` rows.
std::vector<int> detectFillDown(const CsvPreview& raw, int minRows = 10);
// The preview as the import produces it with fill-down: empty cells of fillDown columns take the
// value above.
void applyFillDown(CsvPreview& preview, const CsvImportSpec& spec);
bool hasFillDown(const CsvImportSpec& spec);
// The statement that rewrites an imported table with fill-down applied in row order (rowid).
std::string fillDownSql(const std::string& relation, const std::string& tempRelation, const CsvImportSpec& spec);

struct CsvConversionIssue {
    std::string column;
    ColumnKind kind = ColumnKind::Text;
    std::uint64_t count = 0;
};

}  // namespace eda::data
