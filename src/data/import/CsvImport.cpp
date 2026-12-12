#include "data/import/CsvImport.h"

#include "data/duckdb/DuckDb.h"

#include <algorithm>

namespace eda::data {

CsvImportSpec specFromSniff(const CsvSniffResult& sniff) {
    CsvImportSpec spec;
    spec.dialect = sniff.dialect;
    for (const auto& c : sniff.columns) spec.columns.push_back({c.name, c.kind, c.format});
    return spec;
}

std::string csvScanSql(const std::filesystem::path& path, const CsvImportSpec& spec) {
    const CsvDialect& d = spec.dialect;
    std::string nulls = "[''";
    for (const auto& t : d.nullTokens) nulls += ", " + quoteLiteral(t);
    nulls += "]";
    std::string cols = "{";
    for (std::size_t i = 0; i < spec.columns.size(); ++i) cols += (i ? ", " : "") + quoteLiteral(spec.columns[i].name) + ": 'VARCHAR'";
    cols += "}";
    return "read_csv(" + sqlPath(path) + ", auto_detect = false, delim = " + quoteLiteral(std::string(1, d.delimiter)) +
           ", quote = " + quoteLiteral(std::string(1, d.quote)) + ", escape = " + quoteLiteral(std::string(1, d.quote)) +
           ", header = " + (d.header ? "true" : "false") + ", skip = " + std::to_string(d.skipLines) +
           ", encoding = " + quoteLiteral(d.encoding) + ", nullstr = " + nulls +
           ", null_padding = true" + (d.quotedNewlines ? std::string(", parallel = false") : std::string()) + ", columns = " + cols + ")";
}

std::string conversionExpr(const std::string& raw, const CsvColumnSpec& col, const CsvDialect& d) {
    const std::string t = "trim(" + raw + ")";
    // numbers: drop the thousands separator, then make the decimal separator a dot
    std::string num = t;
    if (d.thousands) num = "replace(" + num + ", " + quoteLiteral(std::string(1, d.thousands)) + ", '')";
    if (d.decimal != '.') num = "replace(" + num + ", " + quoteLiteral(std::string(1, d.decimal)) + ", '.')";
    switch (col.kind) {
        case ColumnKind::Integer: return "TRY_CAST(" + num + " AS BIGINT)";
        case ColumnKind::Double: return "TRY_CAST(" + num + " AS DOUBLE)";
        case ColumnKind::Boolean: return "TRY_CAST(" + t + " AS BOOLEAN)";
        case ColumnKind::Date: return "CAST(try_strptime(" + t + ", " + quoteLiteral(col.format) + ") AS DATE)";
        case ColumnKind::Timestamp: {
            const std::string datePart = timestampDatePart(col.format);
            if (datePart == col.format) return "try_strptime(" + t + ", " + quoteLiteral(col.format) + ")";
            // date-only values (midnight written without its time) are accepted too
            return "coalesce(try_strptime(" + t + ", " + quoteLiteral(col.format) + "), try_strptime(" + t + ", " + quoteLiteral(datePart) + "))";
        }
        case ColumnKind::Time:
            return "CAST(try_strptime('2000-01-01 ' || " + t + ", " + quoteLiteral("%Y-%m-%d " + col.format) + ") AS TIME)";
        case ColumnKind::Duration: return "TRY_CAST(" + t + " AS INTERVAL)";
        case ColumnKind::Text: return raw;
    }
    return raw;
}

std::vector<int> detectFillDown(const CsvPreview& raw, int minRows) {
    std::vector<int> out;
    const int rows = int(raw.rows.size());
    if (rows < minRows) return out;
    for (int c = 0; c < int(raw.columns.size()); ++c) {
        if (!raw.rows[0][std::size_t(c)] || raw.rows[0][std::size_t(c)]->empty()) continue;
        int later = 0;
        for (int r = 1; r < rows; ++r) {
            const auto& v = raw.rows[std::size_t(r)][std::size_t(c)];
            if (v && !v->empty()) ++later;
        }
        if (later * 10 <= rows - 1) out.push_back(c);  // at most 10 % of the later rows have a value
    }
    return out;
}

void applyFillDown(CsvPreview& p, const CsvImportSpec& spec) {
    for (std::size_t c = 0; c < spec.columns.size() && c < p.columns.size(); ++c) {
        if (!spec.columns[c].fillDown) continue;
        std::optional<std::string> last;
        for (auto& row : p.rows) {
            if (row[c] && !row[c]->empty()) last = row[c];
            else if (last) row[c] = last;
        }
    }
}

bool hasFillDown(const CsvImportSpec& spec) {
    return std::any_of(spec.columns.begin(), spec.columns.end(), [](const CsvColumnSpec& c) { return c.fillDown; });
}

std::string fillDownSql(const std::string& relation, const std::string& tempRelation, const CsvImportSpec& spec) {
    std::string replace;
    for (const auto& c : spec.columns) {
        if (!c.fillDown) continue;
        const std::string q = quoteIdentifier(c.name);
        replace += (replace.empty() ? "" : ", ") + std::string("last_value(") + q +
                   " IGNORE NULLS) OVER (ORDER BY rowid ROWS BETWEEN UNBOUNDED PRECEDING AND CURRENT ROW) AS " + q;
    }
    if (replace.empty()) return {};
    return "CREATE TABLE " + tempRelation + " AS SELECT * REPLACE (" + replace + ") FROM " + relation + " ORDER BY rowid";
}

std::string csvSelectSql(const std::filesystem::path& path, const CsvImportSpec& spec) {
    std::string sel = "SELECT ";
    for (std::size_t i = 0; i < spec.columns.size(); ++i) {
        const auto& c = spec.columns[i];
        sel += (i ? ", " : "") + conversionExpr(quoteIdentifier(c.name), c, spec.dialect) + " AS " + quoteIdentifier(c.name);
    }
    return sel + " FROM " + csvScanSql(path, spec);
}

Result<CsvPreview> csvPreview(Connection& conn, const std::filesystem::path& path, const CsvImportSpec& spec, int limit,
                              const ExecuteOptions& exec) {
    CsvPreview out;
    if (spec.columns.empty()) return out;
    std::string sel = "SELECT ";
    for (std::size_t i = 0; i < spec.columns.size(); ++i) {
        const auto q = quoteIdentifier(spec.columns[i].name);
        sel += (i ? ", " : "") + std::string("CAST(") + q + " AS VARCHAR) AS " + q;
        out.columns.push_back(spec.columns[i].name);
    }
    sel += " FROM (" + csvSelectSql(path, spec) + ") LIMIT " + std::to_string(limit);
    EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, sel, exec));
    for (;;) {
        EDA_ASSIGN_OR_RETURN(DataChunk chunk, qr.fetchChunk());
        if (!chunk.valid()) break;
        const auto n = chunk.size();
        const std::size_t first = out.rows.size();
        out.rows.resize(first + n, std::vector<std::optional<std::string>>(spec.columns.size()));
        for (std::uint64_t c = 0; c < chunk.columnCount(); ++c) {
            duckdb_vector v = chunk.vector(c);
            auto* data = static_cast<duckdb_string_t*>(duckdb_vector_get_data(v));
            std::uint64_t* validity = duckdb_vector_get_validity(v);
            for (std::uint64_t r = 0; r < n; ++r) {
                if (validity && !duckdb_validity_row_is_valid(validity, r)) continue;
                out.rows[first + r][c] = std::string(duckdb_string_t_data(&data[r]), duckdb_string_t_length(data[r]));
            }
        }
    }
    return out;
}

std::string csvConversionCheckSql(const std::filesystem::path& path, const CsvImportSpec& spec, std::size_t firstTyped, std::size_t maxTyped) {
    std::string sel;
    std::size_t typed = 0;
    for (const auto& c : spec.columns) {
        if (c.kind == ColumnKind::Text) continue;
        const std::size_t k = typed++;
        if (k < firstTyped || k - firstTyped >= maxTyped) continue;
        const std::string raw = quoteIdentifier(c.name);
        // Values that are not empty, minus values that convert (an empty one never does). One count with a
        // filter per column says the same, but its planning time grows with the square of the number of
        // columns (54 s for 2,000). ltrim, not trim: trim(x) is also part of the conversion, and DuckDB's
        // search for common parts is as slow.
        sel += (sel.empty() ? "" : ", ") + std::string("count(nullif(ltrim(") + raw + "), '')) - count(" +
               conversionExpr(raw, c, spec.dialect) + ")";
    }
    return sel.empty() ? std::string() : "SELECT " + sel + " FROM " + csvScanSql(path, spec);
}

}  // namespace eda::data
