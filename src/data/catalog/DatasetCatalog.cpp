#include "data/catalog/DatasetCatalog.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <format>

#include "core/Logger.h"
#include "core/Paths.h"
#include "core/Stopwatch.h"
#include "data/import/CsvSniffer.h"

namespace eda::data {

const char* toString(SourceFormat f) noexcept {
    switch (f) {
        case SourceFormat::Csv: return "CSV";
        case SourceFormat::Parquet: return "Parquet";
        case SourceFormat::Json: return "JSON";
        case SourceFormat::Database: return "Database";
        case SourceFormat::Documents: return "Documents";
        case SourceFormat::Log: return "Log";
    }
    return "";
}
const char* toString(StorageMode m) noexcept { return m == StorageMode::Linked ? "Linked" : "Imported"; }

Result<SourceFormat> detectFormat(const std::filesystem::path& path) {
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (ext == ".csv" || ext == ".tsv" || ext == ".txt") return SourceFormat::Csv;
    if (ext == ".parquet" || ext == ".pq") return SourceFormat::Parquet;
    return Status(ErrorCode::InvalidArgument,
                  "Unsupported file type '" + ext + "'. Use CSV/TSV (.csv, .tsv, .txt) or Parquet here.");
}

std::string sourceScanSql(const std::filesystem::path& path, SourceFormat format) {
    return format == SourceFormat::Csv ? "read_csv(" + sqlPath(path) + ")" : "read_parquet(" + sqlPath(path) + ")";
}

namespace {

std::string fnv1aHex(const std::string& s) {
    std::uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    char buf[17];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(h));
    return buf;
}

std::string fileTimeUtc(const std::filesystem::file_time_type& ft) {
    const auto sys = std::chrono::clock_cast<std::chrono::system_clock>(ft);
    const auto secs = std::chrono::floor<std::chrono::seconds>(sys);
    return std::format("{:%Y-%m-%dT%H:%M:%SZ}", secs);
}

Result<std::vector<ColumnInfo>> describe(Connection& conn, const std::string& relation, const ExecuteOptions& exec) {
    EDA_ASSIGN_OR_RETURN(QueryResult qr,
                         execute(conn, "SELECT column_name, column_type FROM (DESCRIBE " + relation + ")", exec));
    std::vector<ColumnInfo> cols;
    for (;;) {
        EDA_ASSIGN_OR_RETURN(DataChunk chunk, qr.fetchChunk());
        if (!chunk.valid()) break;
        auto* names = static_cast<duckdb_string_t*>(duckdb_vector_get_data(chunk.vector(0)));
        auto* types = static_cast<duckdb_string_t*>(duckdb_vector_get_data(chunk.vector(1)));
        for (std::uint64_t r = 0; r < chunk.size(); ++r) {
            cols.push_back({std::string(duckdb_string_t_data(&names[r]), duckdb_string_t_length(names[r])),
                            std::string(duckdb_string_t_data(&types[r]), duckdb_string_t_length(types[r]))});
        }
    }
    return cols;
}

}  // namespace

Result<DatasetInfo> DatasetCatalog::importFile(Connection& conn, const std::filesystem::path& path,
                                               const ImportOptions& options, const ExecuteOptions& exec) {
    Stopwatch sw;
    EDA_RETURN_IF_ERROR(checkPathLength(path));
    std::error_code ec;
    const auto absPath = std::filesystem::absolute(path, ec);
    if (ec || !std::filesystem::is_regular_file(absPath, ec))
        return Status(ErrorCode::NotFound, "Source file not found: " + path.generic_string());
    EDA_ASSIGN_OR_RETURN(SourceFormat format, detectFormat(absPath));
    if (format == SourceFormat::Csv) EDA_RETURN_IF_ERROR(checkCsvColumnCount(absPath));

    DatasetInfo info;
    {
        std::lock_guard lock(mutex_);
        info.id = nextId_++;
    }
    info.source = absPath;
    info.format = format;
    info.mode = options.mode;
    info.name = options.displayName.empty() ? absPath.stem().string() : options.displayName;
    info.relation = quoteIdentifier("ds_" + std::to_string(info.id));
    info.sourceBytes = std::filesystem::file_size(absPath, ec);
    const auto mtime = std::filesystem::last_write_time(absPath, ec);
    info.sourceModifiedUtc = ec ? "" : fileTimeUtc(mtime);
    info.fingerprint = fnv1aHex(absPath.generic_string() + "|" + std::to_string(info.sourceBytes) + "|" +
                                info.sourceModifiedUtc);

    const bool withSpec = format == SourceFormat::Csv && options.csv.has_value();
    if (withSpec && options.csv->columns.empty()) return Status(ErrorCode::InvalidArgument, "CSV import spec has no columns");
    const bool fill = withSpec && hasFillDown(*options.csv);
    if (fill && options.mode != StorageMode::Imported)
        return Status(ErrorCode::InvalidArgument, "Fill down needs the data copied into the project (it follows the imported row order)");
    const std::string select = withSpec ? csvSelectSql(absPath, *options.csv) : "SELECT * FROM " + sourceScanSql(absPath, format);
    const std::string ddl = std::string(options.mode == StorageMode::Imported ? "CREATE TABLE " : "CREATE VIEW ") +
                            info.relation + " AS " + select;

    ExecuteOptions step = exec;
    step.stage = options.mode == StorageMode::Imported ? std::string("Importing ") + toString(format)
                                                       : std::string("Linking ") + toString(format);
    if (Status st = executeStatement(conn, ddl, step); !st.isOk())
        return st.withContext("Import of '" + absPath.generic_string() + "' failed");

    // Anything below failing must not leave a half-registered relation behind.
    auto rollback = [&](const Status& st) -> Status {
        const std::string drop = std::string(options.mode == StorageMode::Imported ? "DROP TABLE IF EXISTS "
                                                                                   : "DROP VIEW IF EXISTS ") +
                                 info.relation;
        (void)executeStatement(conn, drop);
        return st;
    };

    if (fill) {
        // report columns: empty cells take the value above, in file (rowid) order
        step.stage = "Filling down";
        const std::string temp = quoteIdentifier("ds_" + std::to_string(info.id) + "_fill");
        Status st = executeStatement(conn, fillDownSql(info.relation, temp, *options.csv), step);
        if (st.isOk()) st = executeStatement(conn, "DROP TABLE " + info.relation, step);
        if (st.isOk()) st = executeStatement(conn, "ALTER TABLE " + temp + " RENAME TO " + info.relation, step);
        if (!st.isOk()) {
            (void)executeStatement(conn, "DROP TABLE IF EXISTS " + temp);
            (void)executeStatement(conn, "DROP TABLE IF EXISTS " + info.relation);
            return st.withContext("Fill down of '" + absPath.generic_string() + "' failed");
        }
    }

    step.stage = "Counting rows";
    auto rows = queryInt64(conn, "SELECT count(*) FROM " + info.relation, step);
    if (!rows.isOk()) return rollback(rows.status());
    info.rowCount = static_cast<std::uint64_t>(*rows);

    step.stage = "Reading schema";
    auto cols = describe(conn, info.relation, step);
    if (!cols.isOk()) return rollback(cols.status());
    info.columns = std::move(*cols);
    if (withSpec && info.columns.size() != options.csv->columns.size())
        return rollback(Status(ErrorCode::InvalidArgument, "the file has " + std::to_string(info.columns.size()) +
                                                               " columns, the import spec " + std::to_string(options.csv->columns.size())));

    if (withSpec) {
        std::vector<const CsvColumnSpec*> typed;
        for (const auto& c : options.csv->columns)
            if (c.kind != ColumnKind::Text) typed.push_back(&c);
        for (std::size_t first = 0; first < typed.size(); first += kConversionCheckColumns) {
            step.stage = "Checking conversions";
            auto qr = execute(conn, csvConversionCheckSql(absPath, *options.csv, first), step);
            if (!qr.isOk()) return rollback(qr.status());
            auto chunk = qr->fetchChunk();
            if (!chunk.isOk()) return rollback(chunk.status());
            if (!chunk->valid() || chunk->size() != 1) continue;
            for (std::uint64_t k = 0; k < chunk->columnCount(); ++k) {
                const auto& c = *typed[first + k];
                const auto n = static_cast<const std::int64_t*>(duckdb_vector_get_data(chunk->vector(k)))[0];
                if (n > 0) info.conversionIssues.push_back({c.name, c.kind, static_cast<std::uint64_t>(n)});
            }
        }
    }
    info.importMs = sw.elapsedMs();

    {
        std::lock_guard lock(mutex_);
        datasets_.push_back(info);
    }
    logInfo("catalog", "Dataset registered",
            {field("id", info.id), field("name", info.name), field("format", toString(format)),
             field("mode", toString(options.mode)), field("rows", info.rowCount),
             field("columns", static_cast<std::int64_t>(info.columns.size())), field("source_bytes", info.sourceBytes),
             field("ms", info.importMs), field("fingerprint", info.fingerprint)});
    return info;
}

Result<DatasetInfo> DatasetCatalog::createDerived(Connection& conn, const DatasetInfo& base, const std::string& name,
                                                  const std::string& selectSql, const ExecuteOptions& exec) {
    Stopwatch sw;
    DatasetInfo info = base;
    {
        std::lock_guard lock(mutex_);
        info.id = nextId_++;
    }
    info.name = name;
    info.mode = StorageMode::Imported;
    info.relation = quoteIdentifier("ds_" + std::to_string(info.id));
    info.conversionIssues.clear();
    ExecuteOptions step = exec;
    step.stage = "Creating " + name;
    if (Status st = executeStatement(conn, "CREATE TABLE " + info.relation + " AS " + selectSql, step); !st.isOk())
        return st.withContext("Derived dataset '" + name + "' failed");
    auto rows = queryInt64(conn, "SELECT count(*) FROM " + info.relation, step);
    if (!rows.isOk()) {
        (void)executeStatement(conn, "DROP TABLE IF EXISTS " + info.relation);
        return rows.status();
    }
    info.rowCount = static_cast<std::uint64_t>(*rows);
    auto cols = describe(conn, info.relation, step);
    if (!cols.isOk()) {
        (void)executeStatement(conn, "DROP TABLE IF EXISTS " + info.relation);
        return cols.status();
    }
    info.columns = std::move(*cols);
    info.importMs = sw.elapsedMs();
    {
        std::lock_guard lock(mutex_);
        datasets_.push_back(info);
    }
    logInfo("catalog", "Derived dataset registered", {field("id", info.id), field("name", info.name), field("rows", info.rowCount)});
    return info;
}

Status DatasetCatalog::drop(Connection& conn, int id) {
    auto info = get(id);
    if (!info) return {ErrorCode::NotFound, "Unknown dataset id " + std::to_string(id)};
    const std::string sql = std::string(info->mode == StorageMode::Imported ? "DROP TABLE IF EXISTS " : "DROP VIEW IF EXISTS ") +
                            info->relation;
    EDA_RETURN_IF_ERROR(executeStatement(conn, sql));
    std::lock_guard lock(mutex_);
    std::erase_if(datasets_, [id](const DatasetInfo& d) { return d.id == id; });
    return Status::ok();
}

std::vector<DatasetInfo> DatasetCatalog::list() const {
    std::lock_guard lock(mutex_);
    return datasets_;
}

std::optional<DatasetInfo> DatasetCatalog::get(int id) const {
    std::lock_guard lock(mutex_);
    for (const auto& d : datasets_)
        if (d.id == id) return d;
    return std::nullopt;
}

}  // namespace eda::data
