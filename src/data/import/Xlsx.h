#pragma once
// Excel (.xlsx) sources for the import wizard (Phase 1). A sheet is converted to a UTF-8 CSV
// (RFC 4180 quoting) in a cache folder, then goes through the same CSV wizard and import, so
// detection, typing, warnings and replay are identical for CSV and Excel.
//  * Cells with a date/time number format become ISO text ("2021-08-01 00:10:00", "05:30:00");
//    other numbers are written exactly as stored; shared and inline strings are decoded; booleans
//    become true/false; error cells keep their code (#N/A, …).
//  * Rows missing in the sheet become blank lines, so "lines to skip" equals Excel's row number - 1.
//  * Merged cells are not filled; a report layout (title rows, header on row 9) is handled by the
//    wizard's preamble detection.
// Reads the workbook into memory (zip via miniz, MIT). Qt-free; run inside a job.

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "core/CancellationToken.h"
#include "core/Status.h"

namespace eda::data {

bool isExcelFile(const std::filesystem::path& path);  // by extension: .xlsx / .xlsm

struct XlsxSheetInfo {
    std::string name;
    std::string dimension;  // e.g. "A1:P94702" when the sheet declares it, else empty
};

Result<std::vector<XlsxSheetInfo>> listXlsxSheets(const std::filesystem::path& path);

struct XlsxConvertStats {
    std::uint64_t rows = 0;      // rows written (including blank lines for missing rows)
    std::uint64_t cells = 0;     // non-empty cells
    std::uint64_t dateCells = 0; // cells converted from Excel serial date/time
    int columns = 0;
};

// Writes sheet `sheet` of `path` as CSV to `outCsv` (atomically: temp file + rename).
Result<XlsxConvertStats> xlsxSheetToCsv(const std::filesystem::path& path, const std::string& sheet,
                                        const std::filesystem::path& outCsv, const CancellationToken* token = nullptr);

// Exposed for tests: Excel serial → ISO text ("YYYY-MM-DD", "YYYY-MM-DD HH:MM:SS[.mmm]", "HH:MM:SS").
std::string excelSerialToIso(double serial, bool date1904, bool hasDate, bool hasTime);
// Exposed for tests: does an Excel number format code show a date and/or a time?
void excelFormatKind(const std::string& formatCode, bool& hasDate, bool& hasTime);

}  // namespace eda::data
