#pragma once
// CSV dialect and column-type detection for the import wizard (Phase 1, UPGRADE_PLAN §6).
//
// Reads a bounded sample (the head plus evenly spaced chunks of a large file), never the
// whole file, and never writes. Detects: encoding (BOM / UTF-8 validity / Latin-1 fallback),
// delimiter, preamble lines before the header (report titles, "#" comments), header row
// (also one written as a "# " comment, as Greenbyte exports do), decimal and thousands
// separators, null tokens ("NaN", "-", "NA", …), and per column a kind (integer, double,
// boolean, date, timestamp, time, text) with a DuckDB strptime format for dates.
// Everything that a user should know about becomes an ImportWarning with a count and
// an example; counts refer to the sample unless `sampledWholeFile` is true.
//
// Qt-free; runs inside a background job (no file IO on the GUI thread).

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "core/CancellationToken.h"
#include "core/Status.h"

namespace eda::data {

// Duration: "HH:MM:SS" where the hours can exceed 23 (stop durations), read as INTERVAL.
enum class ColumnKind { Integer, Double, Boolean, Date, Timestamp, Time, Duration, Text };
const char* toString(ColumnKind k) noexcept;
// DuckDB SQL type for a kind.
const char* duckdbType(ColumnKind k) noexcept;

struct CsvDialect {
    std::string encoding = "utf-8";  // DuckDB names: "utf-8", "utf-16", "latin-1"
    char delimiter = ',';
    char quote = '"';
    int skipLines = 0;               // physical lines before the header (or first data row)
    bool header = true;
    char decimal = '.';
    char thousands = 0;              // 0 = none seen
    std::vector<std::string> nullTokens;  // besides the empty string
    // Some quoted value (or header cell) contains a line break: DuckDB must then read the file
    // with one thread (its parallel scan with null_padding cannot resync inside quotes).
    bool quotedNewlines = false;
};

struct ColumnGuess {
    std::string rawName;   // as written in the file (may contain line breaks or a "# " prefix)
    std::string name;      // cleaned: single spaces, no comment prefix, unique, never empty
    ColumnKind kind = ColumnKind::Text;
    std::string format;    // strptime format for Date/Timestamp/Time, else empty
    bool thousands = false;          // some values use the thousands separator
    std::uint64_t values = 0;        // non-null values in the sample
    std::uint64_t nulls = 0;         // empty cells and null tokens in the sample
    std::uint64_t nonConforming = 0; // values that do not fit `kind` (become empty on import)
    std::string example;             // first non-conforming value
};

struct ImportWarning {
    std::string code;      // stable id, e.g. "thousands_separator" (see CsvSniffer.cpp)
    std::string severity;  // "warning" or "info"
    std::string column;    // empty when it concerns the whole file
    std::uint64_t count = 0;
    std::string message;   // one sentence for Problems / the wizard
};

struct CsvSniffOptions {
    std::size_t headBytes = 2u << 20;    // first 2 MB
    int chunks = 8;                      // plus up to 8 chunks spread over the rest
    std::size_t chunkBytes = 256u << 10; // of 256 KB each
    int previewRows = 100;
    const CancellationToken* token = nullptr;
    // User overrides from the import wizard (detection still runs for everything else).
    char forceDelimiter = 0;     // 0 = detect
    int forceSkipLines = -1;     // -1 = detect
    int forceHeader = -1;        // -1 = detect, 0 = no header, 1 = header
    std::string forceEncoding;   // "" = detect; "utf-8" or "latin-1" (UTF-16 needs a BOM)
};

struct CsvSniffResult {
    CsvDialect dialect;
    std::vector<ColumnGuess> columns;
    std::vector<ImportWarning> warnings;
    std::vector<std::vector<std::string>> preview;  // first data rows, raw text (UTF-8)
    std::vector<std::string> preamble;              // the skipped lines (UTF-8), at most 20
    std::uint64_t fileBytes = 0;
    std::uint64_t sampledBytes = 0;
    std::uint64_t sampledRows = 0;
    bool sampledWholeFile = false;
};

Result<CsvSniffResult> sniffCsv(const std::filesystem::path& path, const CsvSniffOptions& options = {});

// The widest CSV file that is imported (as many columns as a spreadsheet holds). v1.0-rc8: a file with 300,000
// columns ran DuckDB out of memory and, under load, out of stack; such files are now refused before DuckDB reads
// them. The fields of the first line are counted for each usual delimiter (quotes are not followed).
inline constexpr std::size_t kMaxCsvColumns = 16384;
Status checkCsvColumnCount(const std::filesystem::path& path);

// Exposed for tests: the cleaned, unique column names for raw header cells.
std::vector<std::string> cleanColumnNames(const std::vector<std::string>& raw);

// The date part of a timestamp format ("%Y-%m-%d %H:%M:%S" -> "%Y-%m-%d"); date-only values in a
// timestamp column are read as midnight.
std::string timestampDatePart(const std::string& timestampFormat);

// Bytes of a text file as UTF-8 (by byte-order mark, then UTF-8 if valid, else Latin-1), without the mark.
std::string decodeTextBytes(const std::string& bytes);

}  // namespace eda::data
