#include "data/catalog/ColumnProfile.h"

#include <cstdio>

namespace eda::data {

namespace {

bool isNumeric(const std::string& t) {
    static const char* kinds[] = {"TINYINT", "SMALLINT", "INTEGER", "BIGINT", "HUGEINT", "UTINYINT", "USMALLINT", "UINTEGER",
                                  "UBIGINT", "FLOAT", "DOUBLE", "REAL"};
    for (const char* k : kinds) {
        if (t == k) return true;
    }
    return t.rfind("DECIMAL", 0) == 0;
}

bool isTime(const std::string& t) { return t.rfind("TIMESTAMP", 0) == 0 || t == "DATE"; }

std::string readString(DataChunk& chunk, std::uint64_t col, std::uint64_t row) {
    duckdb_vector v = chunk.vector(col);
    std::uint64_t* validity = duckdb_vector_get_validity(v);
    if (validity && !duckdb_validity_row_is_valid(validity, row)) return {};
    auto* d = static_cast<duckdb_string_t*>(duckdb_vector_get_data(v));
    return std::string(duckdb_string_t_data(&d[row]), duckdb_string_t_length(d[row]));
}

double readDouble(DataChunk& chunk, std::uint64_t col, std::uint64_t row) {
    duckdb_vector v = chunk.vector(col);
    std::uint64_t* validity = duckdb_vector_get_validity(v);
    if (validity && !duckdb_validity_row_is_valid(validity, row)) return 0.0;
    return static_cast<const double*>(duckdb_vector_get_data(v))[row];
}

bool isText(const std::string& t) { return t == "VARCHAR"; }

std::string literal(double v) {  // every digit: std::to_string has only 6 decimals
    char b[64];
    std::snprintf(b, sizeof b, "%.17g", v);
    return b;
}

std::int64_t readInt(DataChunk& chunk, std::uint64_t col, std::uint64_t row) {
    duckdb_vector v = chunk.vector(col);
    std::uint64_t* validity = duckdb_vector_get_validity(v);
    if (validity && !duckdb_validity_row_is_valid(validity, row)) return 0;
    return static_cast<const std::int64_t*>(duckdb_vector_get_data(v))[row];
}

}  // namespace

bool looksLikeFreeText(double avgLength, double avgWords, std::uint64_t distinct) {
    return avgLength >= 12.0 && avgWords >= 2.5 && distinct >= 10;
}

std::string manyColumnsWarning(std::size_t columns) {
    if (columns <= kMaxProfiledColumns) return {};
    return "There are " + std::to_string(columns) + " columns. Only the first " + std::to_string(kMaxProfiledColumns) +
           " get a full column summary and the checks that need it; for the others only missing values are counted.";
}

Result<ColumnProfiles> profileColumns(Connection& conn, const DatasetInfo& info, int bins, std::uint64_t sampleRows,
                                      const ExecuteOptions& exec) {
    ColumnProfiles out;
    if (info.columns.empty()) return out;
    // 1) full scan: rows and nulls per column
    std::string sel = "SELECT count(*)";
    for (const auto& c : info.columns) sel += ", count(*) - count(" + quoteIdentifier(c.name) + ")";
    {
        EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, sel + " FROM " + info.relation, exec));
        EDA_ASSIGN_OR_RETURN(DataChunk chunk, qr.fetchChunk());
        if (!chunk.valid() || chunk.size() != 1) return Status{ErrorCode::QueryError, "profile query returned no row"};
        out.rows = static_cast<std::uint64_t>(readInt(chunk, 0, 0));
        for (std::size_t i = 0; i < info.columns.size(); ++i) {
            ColumnProfile p;
            p.name = info.columns[i].name;
            p.type = info.columns[i].type;
            p.nulls = static_cast<std::uint64_t>(readInt(chunk, i + 1, 0));
            p.nullShare = out.rows ? double(p.nulls) / double(out.rows) : 0.0;
            out.columns.push_back(std::move(p));
        }
    }
    // 2) sample (materialized once) for min/max, distinct and histograms
    out.sampled = out.rows > sampleRows;
    out.sampledRows = std::min(out.rows, sampleRows);
    const std::string sample = "eda_profile_sample";
    std::string sampled;  // only the columns that get details: every query on a very wide table is slow
    for (std::size_t i = 0; i < info.columns.size() && i < kMaxProfiledColumns; ++i) sampled += (i ? ", " : "") + quoteIdentifier(info.columns[i].name);
    EDA_RETURN_IF_ERROR(executeStatement(conn, "CREATE OR REPLACE TEMP TABLE " + sample + " AS SELECT " + sampled + " FROM " + info.relation +
                                                   (out.sampled ? " USING SAMPLE " + std::to_string(sampleRows) + " ROWS (reservoir, 42)" : std::string()),
                                         exec));
    struct Drop {
        Connection& c;
        std::string t;
        ~Drop() { (void)executeStatement(c, "DROP TABLE IF EXISTS " + t); }
    } drop{conn, sample};

    for (std::size_t index = 0; index < out.columns.size() && index < kMaxProfiledColumns; ++index) {
        auto& p = out.columns[index];
        const std::string q = quoteIdentifier(p.name);
        const bool num = isNumeric(p.type), time = isTime(p.type);
        // numeric value used for binning: the number itself, or epoch seconds for time columns
        // (NULL for NaN and infinite values, which have no bin)
        const std::string raw = time ? "CAST(epoch(" + q + ") AS DOUBLE)" : "CAST(" + q + " AS DOUBLE)";
        const std::string finite = "isfinite(" + (time ? q : raw) + ")";
        const std::string x = "(CASE WHEN " + finite + " THEN " + raw + " END)";
        std::string agg = "SELECT approx_count_distinct(" + q + ")";
        if (num || time) agg += ", CAST(min(" + q + ") FILTER (WHERE " + finite + ") AS VARCHAR), CAST(max(" + q + ") FILTER (WHERE " + finite + ") AS VARCHAR), min(" + x + "), max(" + x + ")";
        const bool text = isText(p.type);
        if (text) {
            // empty strings do not count as values; words = runs of non-blank characters
            const std::string v = "nullif(trim(" + q + "), '')";
            agg += ", CAST(avg(length(" + v + ")) AS DOUBLE), CAST(avg(len(regexp_split_to_array(" + v + ", '\\s+'))) AS DOUBLE)";
        }
        EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, agg + " FROM " + sample, exec));
        EDA_ASSIGN_OR_RETURN(DataChunk chunk, qr.fetchChunk());
        if (!chunk.valid() || chunk.size() != 1) continue;
        p.distinct = static_cast<std::uint64_t>(readInt(chunk, 0, 0));
        if (text) {
            p.avgLength = readDouble(chunk, 1, 0);
            p.avgWords = readDouble(chunk, 2, 0);
            p.looksLikeText = looksLikeFreeText(p.avgLength, p.avgWords, p.distinct);
        }
        if (!(num || time)) continue;
        p.min = readString(chunk, 1, 0);
        p.max = readString(chunk, 2, 0);
        if (p.min.empty()) continue;  // no (finite) values
        const double lo = static_cast<const double*>(duckdb_vector_get_data(chunk.vector(3)))[0];
        const double hi = static_cast<const double*>(duckdb_vector_get_data(chunk.vector(4)))[0];
        p.histogram.assign(std::size_t(bins), 0);
        const double width = hi > lo ? (hi - lo) / bins : 1.0;
        const std::string bucket = "LEAST(" + std::to_string(bins - 1) + ", CAST(floor((" + x + " - (" + literal(lo) + ")) / " +
                                   literal(width) + ") AS BIGINT))";
        EDA_ASSIGN_OR_RETURN(QueryResult hq, execute(conn, "SELECT " + bucket + " AS b, count(*) FROM " + sample + " WHERE " + x +
                                                               " IS NOT NULL GROUP BY 1 ORDER BY 1",
                                                     exec));
        for (;;) {
            EDA_ASSIGN_OR_RETURN(DataChunk hc, hq.fetchChunk());
            if (!hc.valid()) break;
            for (std::uint64_t r = 0; r < hc.size(); ++r) {
                const auto b = readInt(hc, 0, r);
                if (b >= 0 && b < bins) p.histogram[std::size_t(b)] = static_cast<std::uint64_t>(readInt(hc, 1, r));
            }
        }
    }
    return out;
}

}  // namespace eda::data
