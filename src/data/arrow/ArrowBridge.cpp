#include "data/arrow/ArrowBridge.h"

#include <arrow/c/abi.h>
#include <arrow/c/bridge.h>

#include <atomic>
#include <string>
#include <vector>

namespace eda::data {

Status fromArrow(const arrow::Status& st, std::string_view context) {
    if (st.ok()) return Status::ok();
    ErrorCode code = ErrorCode::Internal;
    if (st.IsIOError()) code = ErrorCode::IoError;
    else if (st.IsInvalid() || st.IsTypeError()) code = ErrorCode::InvalidArgument;
    else if (st.IsOutOfMemory()) code = ErrorCode::OutOfMemory;
    else if (st.IsCancelled()) code = ErrorCode::Cancelled;
    std::string msg = st.ToString();
    if (!context.empty()) msg = std::string(context) + ": " + msg;
    return {code, msg};
}

namespace {

// Owns duckdb_error_data returned by the Arrow conversion functions.
Status takeDuckError(duckdb_error_data err, const char* what) {
    if (!err) return Status::ok();
    Status st;
    if (duckdb_error_data_has_error(err)) {
        const char* m = duckdb_error_data_message(err);
        st = Status(ErrorCode::Internal, std::string(what) + ": " + (m ? m : "unknown error"));
    }
    duckdb_destroy_error_data(&err);
    return st;
}

class ArrowOptions {
public:
    explicit ArrowOptions(QueryResult& qr) : opts_(duckdb_result_get_arrow_options(qr.raw())) {}
    ~ArrowOptions() {
        if (opts_) duckdb_destroy_arrow_options(&opts_);
    }
    ArrowOptions(const ArrowOptions&) = delete;
    ArrowOptions& operator=(const ArrowOptions&) = delete;
    duckdb_arrow_options get() const { return opts_; }

private:
    duckdb_arrow_options opts_;
};

Result<std::shared_ptr<arrow::Schema>> schemaOf(QueryResult& qr, const ArrowOptions& opts) {
    const auto n = qr.columnCount();
    std::vector<duckdb_logical_type> types(n);
    std::vector<std::string> names(n);
    std::vector<const char*> namePtrs(n);
    for (std::uint64_t i = 0; i < n; ++i) {
        types[i] = duckdb_column_logical_type(qr.raw(), i);
        names[i] = qr.columnName(i);
        namePtrs[i] = names[i].c_str();
    }
    ArrowSchema cSchema{};
    Status st = takeDuckError(duckdb_to_arrow_schema(opts.get(), types.data(), namePtrs.data(), n, &cSchema),
                              "duckdb_to_arrow_schema");
    for (auto& t : types) duckdb_destroy_logical_type(&t);
    EDA_RETURN_IF_ERROR(st);
    auto imported = arrow::ImportSchema(&cSchema);  // takes ownership (releases cSchema)
    if (!imported.ok()) return fromArrow(imported.status(), "ImportSchema");
    return *imported;
}

// Groups consecutive batches into ~targetRows-row batches before forwarding.
class Coalescer {
public:
    Coalescer(std::int64_t targetRows, const BatchCallback& sink, ArrowStreamStats& stats)
        : target_(targetRows), sink_(sink), stats_(stats) {}
    Status push(std::shared_ptr<arrow::RecordBatch> b) {
        stats_.rows += b->num_rows();
        if (target_ <= 0) {
            ++stats_.batches;
            return sink_(b);
        }
        rows_ += b->num_rows();
        pending_.push_back(std::move(b));
        return rows_ >= target_ ? flush() : Status::ok();
    }
    Status flush() {
        if (pending_.empty()) return Status::ok();
        std::shared_ptr<arrow::RecordBatch> out = pending_.front();
        if (pending_.size() > 1) {
            auto merged = arrow::ConcatenateRecordBatches(pending_);
            if (!merged.ok()) return fromArrow(merged.status(), "ConcatenateRecordBatches");
            out = *merged;
        }
        pending_.clear();
        rows_ = 0;
        ++stats_.batches;
        return sink_(out);
    }

private:
    std::int64_t target_;
    const BatchCallback& sink_;
    ArrowStreamStats& stats_;
    std::vector<std::shared_ptr<arrow::RecordBatch>> pending_;
    std::int64_t rows_ = 0;
};

// Converts the chunks of `qr` and hands each converted batch to `onBatch`.
Status convertChunks(QueryResult& qr, const ArrowOptions& opts, const std::shared_ptr<arrow::Schema>& schema,
                     const std::function<Status(std::shared_ptr<arrow::RecordBatch>)>& onBatch,
                     const CancellationToken* token) {
    for (;;) {
        if (token && token->isCancelled()) return Status::cancelled("Arrow conversion cancelled");
        EDA_ASSIGN_OR_RETURN(DataChunk chunk, qr.fetchChunk());
        if (!chunk.valid()) return Status::ok();
        if (chunk.size() == 0) continue;
        ArrowArray cArray{};
        EDA_RETURN_IF_ERROR(takeDuckError(duckdb_data_chunk_to_arrow(opts.get(), chunk.handle(), &cArray),
                                          "duckdb_data_chunk_to_arrow"));
        auto batch = arrow::ImportRecordBatch(&cArray, schema);  // takes ownership of cArray
        if (!batch.ok()) return fromArrow(batch.status(), "ImportRecordBatch");
        EDA_RETURN_IF_ERROR(onBatch(std::move(*batch)));
    }
}

std::atomic<std::uint64_t> g_tempCounter{0};

}  // namespace

Result<ArrowStreamStats> forEachArrowBatch(QueryResult& qr, const SchemaCallback& onSchema, const BatchCallback& onBatch,
                                           const CancellationToken* token) {
    ArrowOptions opts(qr);
    EDA_ASSIGN_OR_RETURN(std::shared_ptr<arrow::Schema> schema, schemaOf(qr, opts));
    if (onSchema) EDA_RETURN_IF_ERROR(onSchema(schema));
    ArrowStreamStats stats;
    EDA_RETURN_IF_ERROR(convertChunks(qr, opts, schema, [&](std::shared_ptr<arrow::RecordBatch> b) {
        stats.rows += b->num_rows();
        ++stats.batches;
        return onBatch(b);
    }, token));
    return stats;
}

Result<std::shared_ptr<arrow::Table>> queryToArrowTable(Connection& conn, std::string_view sql,
                                                        const ExecuteOptions& options) {
    EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, sql, options));
    std::shared_ptr<arrow::Schema> schema;
    std::vector<std::shared_ptr<arrow::RecordBatch>> batches;
    auto st = forEachArrowBatch(
        qr,
        [&](const std::shared_ptr<arrow::Schema>& s) {
            schema = s;
            return Status::ok();
        },
        [&](const std::shared_ptr<arrow::RecordBatch>& b) {
            batches.push_back(b);
            return Status::ok();
        },
        options.token);
    if (!st.isOk()) return st.status();
    auto table = arrow::Table::FromRecordBatches(schema, batches);
    if (!table.ok()) return fromArrow(table.status(), "Table::FromRecordBatches");
    return *table;
}

Result<ArrowStreamStats> streamAsArrow(Connection& conn, const StreamSource& source, const ExecuteOptions& options,
                                       const SchemaCallback& onSchema, const BatchCallback& onBatch,
                                       const StreamOptions& stream) {
    std::string relation = source.text;
    bool ownsTemp = false;
    if (!source.isTable) {
        relation = quoteIdentifier("__eda_stream_" + std::to_string(g_tempCounter.fetch_add(1)));
        ExecuteOptions mat = options;
        mat.stage = options.stage.empty() ? "Materializing query" : options.stage + " (materializing)";
        EDA_RETURN_IF_ERROR(executeStatement(conn, "CREATE TEMP TABLE " + relation + " AS " + source.text, mat));
        ownsTemp = true;
    }
    // Ensure the temp table is dropped on every exit path.
    struct TempGuard {
        Connection& c;
        const std::string& rel;
        bool active;
        ~TempGuard() {
            if (active) (void)executeStatement(c, "DROP TABLE IF EXISTS " + rel);
        }
    } guard{conn, relation, ownsTemp};

    ExecuteOptions quiet;
    quiet.token = options.token;  // window queries are short; report rows instead of engine progress
    EDA_ASSIGN_OR_RETURN(std::int64_t total, queryInt64(conn, "SELECT count(*) FROM " + relation, quiet));

    ArrowStreamStats stats;
    Coalescer coalescer(stream.coalesceRows, onBatch, stats);
    std::shared_ptr<arrow::Schema> schema;
    const std::uint64_t window = std::max<std::uint64_t>(1, stream.windowRows);
    const auto totalRows = static_cast<std::uint64_t>(total);

    for (std::uint64_t start = 0; start < totalRows || (totalRows == 0 && !schema); start += window) {
        // Insertion order is preserved for filtered scans (preserve_insertion_order = true),
        // so no ORDER BY (and no sort) is needed within a window.
        EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn,
            "SELECT * FROM " + relation + " WHERE rowid >= " + std::to_string(start) + " AND rowid < " +
                std::to_string(start + window),
            quiet));
        ArrowOptions opts(qr);
        if (!schema) {
            EDA_ASSIGN_OR_RETURN(schema, schemaOf(qr, opts));
            if (onSchema) EDA_RETURN_IF_ERROR(onSchema(schema));
        }
        EDA_RETURN_IF_ERROR(convertChunks(qr, opts, schema,
                                          [&](std::shared_ptr<arrow::RecordBatch> b) { return coalescer.push(std::move(b)); },
                                          options.token));
        if (options.progress)
            options.progress({totalRows ? double(stats.rows) / double(totalRows) : 1.0,
                              static_cast<std::uint64_t>(stats.rows), totalRows, options.stage});
        if (totalRows == 0) break;
    }
    EDA_RETURN_IF_ERROR(coalescer.flush());
    if (stats.rows != total)
        return Status(ErrorCode::Internal, "streamed " + std::to_string(stats.rows) + " rows, expected " +
                                               std::to_string(total) + " (rowids not dense?)");
    return stats;
}

}  // namespace eda::data
