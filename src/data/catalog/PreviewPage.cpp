#include "data/catalog/PreviewPage.h"

#include <cinttypes>
#include <cmath>
#include <cstdio>

#include "core/Stopwatch.h"
#include "data/arrow/ArrowBridge.h"

namespace eda::data {

std::string buildPageSql(const DatasetInfo& ds, std::uint64_t firstRow, std::uint32_t rowCount, PageStrategy strategy) {
    if (strategy == PageStrategy::Auto)
        strategy = ds.mode == StorageMode::Imported ? PageStrategy::RowIdRange : PageStrategy::LimitOffset;
    if (strategy == PageStrategy::RowIdRange) {
        return "SELECT * FROM " + ds.relation + " WHERE rowid >= " + std::to_string(firstRow) +
               " AND rowid < " + std::to_string(firstRow + rowCount) + " ORDER BY rowid";
    }
    return "SELECT * FROM " + ds.relation + " LIMIT " + std::to_string(rowCount) + " OFFSET " + std::to_string(firstRow);
}

namespace {

// Howard Hinnant's civil-from-days (proleptic Gregorian), valid for all int64 days we will see.
void civilFromDays(std::int64_t z, int& y, unsigned& m, unsigned& d) {
    z += 719468;
    const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const auto doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const std::int64_t yy = static_cast<std::int64_t>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    y = static_cast<int>(yy + (m <= 2));
}

std::int64_t floorDiv(std::int64_t a, std::int64_t b) { return a / b - ((a % b != 0) && ((a < 0) != (b < 0))); }

std::string formatTimestamp(std::int64_t value, arrow::TimeUnit::type unit, bool utc) {
    std::int64_t perSec = 1;
    int fracDigits = 0;
    switch (unit) {
        case arrow::TimeUnit::SECOND: perSec = 1; fracDigits = 0; break;
        case arrow::TimeUnit::MILLI: perSec = 1000; fracDigits = 3; break;
        case arrow::TimeUnit::MICRO: perSec = 1000000; fracDigits = 6; break;
        case arrow::TimeUnit::NANO: perSec = 1000000000; fracDigits = 9; break;
    }
    const std::int64_t secs = floorDiv(value, perSec);
    const std::int64_t frac = value - secs * perSec;
    const std::int64_t days = floorDiv(secs, 86400);
    const std::int64_t sod = secs - days * 86400;
    int y;
    unsigned mo, d;
    civilFromDays(days, y, mo, d);
    char buf[64];
    int n = std::snprintf(buf, sizeof(buf), "%04d-%02u-%02u %02d:%02d:%02d", y, mo, d, static_cast<int>(sod / 3600),
                          static_cast<int>((sod / 60) % 60), static_cast<int>(sod % 60));
    if (frac != 0 && fracDigits > 0) {
        n += std::snprintf(buf + n, sizeof(buf) - n, ".%0*" PRId64, fracDigits, frac);
        while (buf[n - 1] == '0') buf[--n] = '\0';  // trim trailing zeros
    }
    std::string s(buf);
    if (utc) s += "Z";
    return s;
}

std::string formatDouble(double v) {
    if (std::isnan(v)) return "NaN";
    if (std::isinf(v)) return v > 0 ? "inf" : "-inf";
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.10g", v);
    return buf;
}

}  // namespace

bool formatArrowCell(const arrow::Array& array, std::int64_t i, std::string& out) {
    if (array.IsNull(i)) {
        out.clear();
        return false;
    }
    using T = arrow::Type;
    switch (array.type_id()) {
        case T::BOOL: out = static_cast<const arrow::BooleanArray&>(array).Value(i) ? "true" : "false"; break;
        case T::INT8: out = std::to_string(static_cast<const arrow::Int8Array&>(array).Value(i)); break;
        case T::INT16: out = std::to_string(static_cast<const arrow::Int16Array&>(array).Value(i)); break;
        case T::INT32: out = std::to_string(static_cast<const arrow::Int32Array&>(array).Value(i)); break;
        case T::INT64: out = std::to_string(static_cast<const arrow::Int64Array&>(array).Value(i)); break;
        case T::UINT8: out = std::to_string(static_cast<const arrow::UInt8Array&>(array).Value(i)); break;
        case T::UINT16: out = std::to_string(static_cast<const arrow::UInt16Array&>(array).Value(i)); break;
        case T::UINT32: out = std::to_string(static_cast<const arrow::UInt32Array&>(array).Value(i)); break;
        case T::UINT64: out = std::to_string(static_cast<const arrow::UInt64Array&>(array).Value(i)); break;
        case T::FLOAT: out = formatDouble(static_cast<const arrow::FloatArray&>(array).Value(i)); break;
        case T::DOUBLE: out = formatDouble(static_cast<const arrow::DoubleArray&>(array).Value(i)); break;
        case T::STRING: out = std::string(static_cast<const arrow::StringArray&>(array).GetView(i)); break;
        case T::LARGE_STRING: out = std::string(static_cast<const arrow::LargeStringArray&>(array).GetView(i)); break;
        case T::STRING_VIEW: out = std::string(static_cast<const arrow::StringViewArray&>(array).GetView(i)); break;
        case T::DATE32: {
            int y;
            unsigned m, d;
            civilFromDays(static_cast<const arrow::Date32Array&>(array).Value(i), y, m, d);
            char buf[16];
            std::snprintf(buf, sizeof(buf), "%04d-%02u-%02u", y, m, d);
            out = buf;
            break;
        }
        case T::TIMESTAMP: {
            const auto& ts = static_cast<const arrow::TimestampArray&>(array);
            const auto& type = static_cast<const arrow::TimestampType&>(*array.type());
            // DuckDB TIMESTAMPTZ exports with timezone "UTC"; naive TIMESTAMP has none.
            out = formatTimestamp(ts.Value(i), type.unit(), !type.timezone().empty());
            break;
        }
        default: {
            auto scalar = array.GetScalar(i);
            out = scalar.ok() ? (*scalar)->ToString() : "<unprintable>";
        }
    }
    return true;
}

Result<PreviewPage> fetchPreviewPage(Connection& conn, const DatasetInfo& ds, std::uint64_t firstRow,
                                     std::uint32_t rowCount, const ExecuteOptions& exec, PageStrategy strategy) {
    Stopwatch sw;
    PreviewPage page;
    page.firstRow = firstRow;
    page.columnCount = static_cast<std::uint32_t>(ds.columns.size());
    if (firstRow >= ds.rowCount || rowCount == 0) return page;

    EDA_ASSIGN_OR_RETURN(std::shared_ptr<arrow::Table> table,
                         queryToArrowTable(conn, buildPageSql(ds, firstRow, rowCount, strategy), exec));
    if (table->num_columns() != static_cast<int>(page.columnCount))
        return Status(ErrorCode::Internal, "Page column count mismatch (schema changed?)");

    const auto rows = static_cast<std::uint32_t>(table->num_rows());
    page.rowCount = rows;
    page.cells.resize(std::size_t(rows) * page.columnCount);
    page.nulls.assign(std::size_t(rows) * page.columnCount, 0);
    for (std::uint32_t c = 0; c < page.columnCount; ++c) {
        std::uint32_t r = 0;
        for (const auto& chunk : table->column(static_cast<int>(c))->chunks()) {
            for (std::int64_t i = 0; i < chunk->length(); ++i, ++r) {
                const std::size_t idx = std::size_t(r) * page.columnCount + c;
                if (!formatArrowCell(*chunk, i, page.cells[idx])) page.nulls[idx] = 1;
            }
        }
    }
    page.fetchMs = sw.elapsedMs();
    return page;
}

}  // namespace eda::data
