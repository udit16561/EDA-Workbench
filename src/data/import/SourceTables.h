#pragma once
// Inputs that are not delimited text, Excel or Parquet, as datasets (import.source step):
//  * JSON / JSON Lines: one row per record. With `flatten`, nested objects become columns
//    ("address.city"); lists (and, without it, objects) stay as JSON text. A file that is one object
//    around one list of records ({"items": [...]}) gives those records. With `explode` (v1.2 U5), the
//    rows are the items of that top-level list column instead (the other fields repeated per item;
//    a row whose list is empty is left out, with a warning).
//  * Log files (v1.2 U5): one row per entry: line (its first line), time, level and message. The time
//    is an ISO date-time in the first 40 characters, or the [dd/Mon/yyyy:HH:MM:SS] of web server logs;
//    the level a word such as INFO, WARN(ING), ERR(OR) in the first 120 characters (WARNING is WARN,
//    ERR is ERROR, CRIT is CRITICAL). The message is the rest after the level, or after the time. When
//    lines have a time, a line without one continues the entry above it (a stack trace).
//  * Database files, SQLite or DuckDB (recognised by their content): one table or, for SQLite, view
//    per dataset. The file is opened read-only and nothing is written next to it: an SQLite file with
//    a pending log (-wal, -journal) is read from a temporary copy.
//  * Text documents (.txt, .md, .docx, .pdf): one row per document or per paragraph, in `text`. PDF
//    files are read by the Python worker (see PdfReader); the others here. With `chunks` (v1.2 U6):
//    one row per chunk: document, page (PDF), section (the last heading: a Markdown # line or a Word
//    Heading/Title paragraph), paragraph (1, 2, … per document), text and length (characters); a
//    paragraph longer than kChunkChars is cut after a sentence (or a space) before that length.
//  * Tables in a Word file (v1.2 U6, kind word_table): `table.name` is its number (1, 2, …) among the
//    document's top-level tables; the first row is the header, the types are found as in a CSV file.
//    Merged cells repeat nothing: the cells they cover are empty. No OCR: pictures are not read.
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

enum class SourceKind { Json, Database, Documents, Log, WordTable };
const char* toString(SourceKind kind);  // json, database, documents, log, word_table
inline constexpr std::size_t kChunkChars = 1500;
std::optional<SourceKind> sourceKindFromString(const std::string& name);
// By extension, without reading the file: .json .jsonl .ndjson | .db .sqlite .sqlite3 .db3 .duckdb |
// .docx .pdf .md | .log. Not .txt, which is a table by default; documents can still include .txt files.
std::optional<SourceKind> sourceKindOf(const std::filesystem::path& path);

struct DatabaseTable {
    std::string schema;  // DuckDB only; "" = main
    std::string name;
    std::string note;  // shown next to the name, e.g. "3 columns, 12 rows" (Word tables)
};
Result<std::vector<DatabaseTable>> listDatabaseTables(Connection& conn, const std::filesystem::path& file, const ExecuteOptions& exec = {});
// The top-level tables of a .docx file: name = 1, 2, …, note = "<columns> columns, <rows> rows" (without the header).
Result<std::vector<DatabaseTable>> listWordTables(const std::filesystem::path& file);

struct TableSource {
    SourceKind kind = SourceKind::Json;
    std::vector<std::filesystem::path> files;  // JSON and databases: exactly one
    std::string name;                          // dataset name
    DatabaseTable table;                       // databases
    bool flatten = true;                       // JSON
    std::string explode;                       // JSON: a top-level list column whose items become the rows
    bool paragraphs = false;                   // documents
    bool chunks = false;                       // documents: one row per chunk (wins over paragraphs)
};

// Writes the text of each page as Parquet (file INTEGER = index in `files`, page INTEGER, text VARCHAR).
using PdfReader = std::function<Status(const std::vector<std::filesystem::path>& files, const std::filesystem::path& parquet,
                                       const CancellationToken* token)>;

// `tempDir` is for short-lived files; `warnings` gets one sentence per thing the user should know.
Result<DatasetInfo> importTableSource(Connection& conn, DatasetCatalog& catalog, const TableSource& source,
                                      const std::filesystem::path& tempDir, const PdfReader& pdfReader,
                                      std::vector<std::string>& warnings, const ExecuteOptions& exec = {});

}  // namespace eda::data
