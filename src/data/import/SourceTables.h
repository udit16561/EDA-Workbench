#pragma once
// Inputs that are not delimited text, Excel or Parquet, as datasets (import.source step):
//  * JSON / JSON Lines: one row per record. With `flatten`, nested objects become columns
//    ("address.city"); lists (and, without it, objects) stay as JSON text. A file that is one object
//    around one list of records ({"items": [...]}) gives those records.
//  * Database files, SQLite or DuckDB (recognised by their content): one table or, for SQLite, view
//    per dataset. The file is opened read-only and nothing is written next to it: an SQLite file with
//    a pending log (-wal, -journal) is read from a temporary copy.
//  * Text documents (.txt, .md, .docx, .pdf): one row per document or per paragraph, in `text`. PDF
//    files are read by the Python worker (see PdfReader); the others here.
// The data is always copied into the workspace. Qt-free; run inside a job.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "core/CancellationToken.h"
#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/duckdb/DuckDb.h"

namespace eda::data {

enum class SourceKind { Json, Database, Documents };
const char* toString(SourceKind kind);  // json, database, documents
std::optional<SourceKind> sourceKindFromString(const std::string& name);
// By extension, without reading the file: .json .jsonl .ndjson | .db .sqlite .sqlite3 .db3 .duckdb |
// .docx .pdf .md. Not .txt, which is a table by default; documents can still include .txt files.
std::optional<SourceKind> sourceKindOf(const std::filesystem::path& path);

struct DatabaseTable {
    std::string schema;  // DuckDB only; "" = main
    std::string name;
};
Result<std::vector<DatabaseTable>> listDatabaseTables(Connection& conn, const std::filesystem::path& file, const ExecuteOptions& exec = {});

struct TableSource {
    SourceKind kind = SourceKind::Json;
    std::vector<std::filesystem::path> files;  // JSON and databases: exactly one
    std::string name;                          // dataset name
    DatabaseTable table;                       // databases
    bool flatten = true;                       // JSON
    bool paragraphs = false;                   // documents
};

// Writes the text of each page as Parquet (file INTEGER = index in `files`, page INTEGER, text VARCHAR).
using PdfReader = std::function<Status(const std::vector<std::filesystem::path>& files, const std::filesystem::path& parquet,
                                       const CancellationToken* token)>;

// `tempDir` is for short-lived files; `warnings` gets one sentence per thing the user should know.
Result<DatasetInfo> importTableSource(Connection& conn, DatasetCatalog& catalog, const TableSource& source,
                                      const std::filesystem::path& tempDir, const PdfReader& pdfReader,
                                      std::vector<std::string>& warnings, const ExecuteOptions& exec = {});

}  // namespace eda::data
