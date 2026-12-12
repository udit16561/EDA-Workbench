#pragma once

#include <arrow/api.h>

#include <cstdint>
#include <string>
#include <vector>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/duckdb/DuckDb.h"

namespace eda::data {

// How a page of rows is located in the underlying relation.
//  - RowIdRange: `WHERE rowid >= a AND rowid < b` on imported tables. DuckDB
//    prunes row groups via rowid, so cost is ~independent of page position.
//    Valid because Phase 0 tables are created once by CTAS and never mutated,
//    so rowids are dense 0..n-1.
//  - LimitOffset: `LIMIT n OFFSET k` with insertion order preserved. Works for
//    linked file views; cost grows with k because preceding rows are scanned.
enum class PageStrategy { Auto, RowIdRange, LimitOffset };

std::string buildPageSql(const DatasetInfo& ds, std::uint64_t firstRow, std::uint32_t rowCount,
                         PageStrategy strategy = PageStrategy::Auto);

// A page of pre-formatted cells, row-major. Formatting happens on the worker
// thread so the GUI thread only indexes strings.
struct PreviewPage {
    std::uint64_t firstRow = 0;
    std::uint32_t rowCount = 0;
    std::uint32_t columnCount = 0;
    std::vector<std::string> cells;  // rowCount * columnCount
    std::vector<std::uint8_t> nulls; // 1 = SQL NULL
    double fetchMs = 0.0;

    const std::string& cell(std::uint32_t r, std::uint32_t c) const { return cells[std::size_t(r) * columnCount + c]; }
    bool isNull(std::uint32_t r, std::uint32_t c) const { return nulls[std::size_t(r) * columnCount + c] != 0; }
};

Result<PreviewPage> fetchPreviewPage(Connection& conn, const DatasetInfo& ds, std::uint64_t firstRow,
                                     std::uint32_t rowCount, const ExecuteOptions& exec = {},
                                     PageStrategy strategy = PageStrategy::Auto);

// Formats one Arrow cell for display. Returns false for NULL.
bool formatArrowCell(const arrow::Array& array, std::int64_t index, std::string& out);

}  // namespace eda::data
