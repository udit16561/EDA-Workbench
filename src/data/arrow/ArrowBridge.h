#pragma once

// DuckDB -> Apache Arrow bridge using the Arrow C Data Interface.
//
// Data path: duckdb_data_chunk --(duckdb_data_chunk_to_arrow, stable C API v1.5.6)-->
//            struct ArrowArray --(arrow::ImportRecordBatch, Arrow C++)--> arrow::RecordBatch
//
// The conversion copies each 2048-row DuckDB vector chunk once into Arrow
// layout; the resulting buffers are owned by Arrow (released via the C Data
// Interface release callback), so the DuckDB result can be destroyed afterwards.
//
// Bounded-memory streaming: DuckDB's streaming-result C API is deprecated, so
// large outputs are read in rowid windows of one row group (122,880 rows) from
// a table. An arbitrary query is first materialized into a TEMP table (buffer
// managed, spillable) and dropped afterwards.

#include <arrow/api.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>

#include "core/Status.h"
#include "data/duckdb/DuckDb.h"

namespace eda::data {

// Converts an arrow::Status into an eda::Status.
Status fromArrow(const arrow::Status& st, std::string_view context = {});

using SchemaCallback = std::function<Status(const std::shared_ptr<arrow::Schema>&)>;
using BatchCallback = std::function<Status(const std::shared_ptr<arrow::RecordBatch>&)>;

struct ArrowStreamStats {
    std::int64_t rows = 0;
    std::int64_t batches = 0;
};

// Converts every chunk of an already-executed (materialized) result.
Result<ArrowStreamStats> forEachArrowBatch(QueryResult& result, const SchemaCallback& onSchema,
                                           const BatchCallback& onBatch, const CancellationToken* token = nullptr);

// Materializes a small/medium query result as an Arrow table (pages, checks, summaries).
Result<std::shared_ptr<arrow::Table>> queryToArrowTable(Connection& conn, std::string_view sql,
                                                        const ExecuteOptions& options = {});

// What to stream: an existing table (with dense rowids, e.g. an imported dataset)
// or any SQL query.
struct StreamSource {
    static StreamSource table(std::string quotedRelation) { return {std::move(quotedRelation), true}; }
    static StreamSource query(std::string sql) { return {std::move(sql), false}; }
    std::string text;
    bool isTable = false;
};

struct StreamOptions {
    std::uint64_t windowRows = 122880;  // DuckDB row-group size: each window prunes to one row group
    std::int64_t coalesceRows = 0;      // > 0: concatenate chunks into batches of ~this many rows
};

// Streams `source` as Arrow record batches with memory bounded by one window.
// Progress (ExecuteOptions::progress) reports rows delivered against the total.
Result<ArrowStreamStats> streamAsArrow(Connection& conn, const StreamSource& source, const ExecuteOptions& options,
                                       const SchemaCallback& onSchema, const BatchCallback& onBatch,
                                       const StreamOptions& stream = {});

}  // namespace eda::data
