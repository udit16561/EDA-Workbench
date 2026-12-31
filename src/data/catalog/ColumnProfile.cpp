#include "data/catalog/ColumnProfile.h"

#include "data/catalog/Approx.h"

#include <cstdio>
#include <optional>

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

// v1.5 Z1: rows, nulls and min/max of every column from a Parquet file's metadata (no scan). nullopt when a
// statistic is missing in any row group or a column is not found: the caller scans instead.
struct ExactStats {
    std::uint64_t rows = 0;
    std::vector<std::uint64_t> nulls;
    std::vector<std::pair<std::string, std::string>> minMax;  // as text; empty = unknown (the sample's range is used)
};

std::optional<ExactStats> parquetStats(Connection& conn, const DatasetInfo& info, const ExecuteOptions& exec) {
    const auto u8 = info.source.u8string();
    const std::string file = quoteLiteral(std::string(u8.begin(), u8.end()));
    ExactStats s;
    for (std::size_t i = 0; i < info.columns.size(); ++i) {
        const auto& c = info.columns[i];
        const bool range = i < kMaxProfiledColumns && (isNumeric(c.type) || isTime(c.type));
        const std::string sql =
            "SELECT count(*)::BIGINT, count(stats_null_count)::BIGINT, CAST(coalesce(sum(stats_null_count), 0) AS BIGINT), CAST(sum(row_group_num_rows) AS BIGINT)" +
            (range ? ", CAST(min(TRY_CAST(stats_min_value AS " + c.type + ")) AS VARCHAR), CAST(max(TRY_CAST(stats_max_value AS " + c.type +
                         ")) AS VARCHAR), count(TRY_CAST(stats_min_value AS " + c.type + "))::BIGINT, count(TRY_CAST(stats_max_value AS " + c.type + "))::BIGINT"
                   : std::string()) +
            " FROM parquet_metadata(" + file + ") WHERE path_in_schema = " + quoteLiteral(c.name);
        auto qr = execute(conn, sql, exec);
        if (!qr) return std::nullopt;
        auto chunk = qr->fetchChunk();
        if (!chunk || !chunk->valid() || chunk->size() != 1) return std::nullopt;
        const std::int64_t groups = readInt(*chunk, 0, 0), withNulls = readInt(*chunk, 1, 0), rows = readInt(*chunk, 3, 0);
        if (groups == 0 || withNulls != groups) return std::nullopt;
        if (i == 0) s.rows = std::uint64_t(rows);
        else if (std::uint64_t(rows) != s.rows) return std::nullopt;
        s.nulls.push_back(std::uint64_t(readInt(*chunk, 2, 0)));
        std::pair<std::string, std::string> mm;
        if (range && readInt(*chunk, 6, 0) == groups && readInt(*chunk, 7, 0) == groups) {
            mm = {readString(*chunk, 4, 0), readString(*chunk, 5, 0)};
            // infinite values in the statistics: the profile shows finite ranges, so the sample decides
            for (const std::string& v : {mm.first, mm.second})
                if (v.find("inf") != std::string::npos || v.find("nan") != std::string::npos) mm = {};
        }
        s.minMax.push_back(std::move(mm));
    }
    return s;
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

Status countDistinctOfAllRows(Connection& conn, const DatasetInfo& info, ColumnProfiles& profiles, const ExecuteOptions& exec) {
    for (std::size_t i = 0; i < profiles.columns.size() && i < kMaxProfiledColumns; ++i) {
        auto& p = profiles.columns[i];
        if (p.distinctExact) continue;
        EDA_ASSIGN_OR_RETURN(approx::Value d, approx::distinctHll(conn, info.relation, quoteIdentifier(p.name), exec));
        p.distinct = std::uint64_t(d.value);
        p.distinctLo = std::uint64_t(d.lo), p.distinctHi = std::uint64_t(d.hi);
        p.distinctExact = d.exact;
        if (p.avgLength > 0) p.looksLikeText = looksLikeFreeText(p.avgLength, p.avgWords, p.distinct);
    }
    profiles.distinctOfAllRows = true;
    return Status::ok();
}

Result<ColumnProfiles> profileColumns(Connection& conn, const DatasetInfo& info, int bins, std::uint64_t sampleRows,
                                      const ExecuteOptions& exec) {
    ColumnProfiles out;
    if (info.columns.empty()) return out;
    // 1) rows, nulls and (v1.5 Z1) the exact finite min/max per column: from a linked Parquet file's metadata
    //    without a scan, else one full scan (min and max are streaming aggregates: no extra memory)
    std::optional<ExactStats> exact;
    if (info.mode == StorageMode::Linked && info.format == SourceFormat::Parquet) exact = parquetStats(conn, info, exec);
    if (!exact) {
        ExactStats s;
        std::string sel = "SELECT count(*)";
        std::vector<int> rangeAt(info.columns.size(), -1);
        int next = 1 + int(info.columns.size());
        for (const auto& c : info.columns) sel += ", count(*) - count(" + quoteIdentifier(c.name) + ")";
        // a table known to fit the sample gets its range from there (step 2)
        const bool ranges = info.rowCount == 0 || info.rowCount > sampleRows;
        for (std::size_t i = 0; ranges && i < info.columns.size() && i < kMaxProfiledColumns; ++i) {
            const auto& c = info.columns[i];
            if (!isNumeric(c.type) && !isTime(c.type)) continue;
            const std::string q = quoteIdentifier(c.name);
            const std::string finite = "isfinite(" + (isTime(c.type) ? q : "CAST(" + q + " AS DOUBLE)") + ")";
            // CASE, not FILTER: every filtered aggregate buffers all inputs of the query, so 1,000 columns ran out of memory
            const std::string v = "CASE WHEN " + finite + " THEN " + q + " END";
            sel += ", CAST(min(" + v + ") AS VARCHAR), CAST(max(" + v + ") AS VARCHAR)";
            rangeAt[i] = next;
            next += 2;
        }
        EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, sel + " FROM " + info.relation, exec));
        EDA_ASSIGN_OR_RETURN(DataChunk chunk, qr.fetchChunk());
        if (!chunk.valid() || chunk.size() != 1) return Status{ErrorCode::QueryError, "profile query returned no row"};
        s.rows = static_cast<std::uint64_t>(readInt(chunk, 0, 0));
        for (std::size_t i = 0; i < info.columns.size(); ++i) {
            s.nulls.push_back(static_cast<std::uint64_t>(readInt(chunk, i + 1, 0)));
            s.minMax.push_back(rangeAt[i] < 0 ? std::pair<std::string, std::string>{}
                                              : std::pair<std::string, std::string>{readString(chunk, rangeAt[i], 0), readString(chunk, rangeAt[i] + 1, 0)});
        }
        exact = std::move(s);
    }
    out.rows = exact->rows;
    for (std::size_t i = 0; i < info.columns.size(); ++i) {
        ColumnProfile p;
        p.name = info.columns[i].name;
        p.type = info.columns[i].type;
        p.nulls = exact->nulls[i];
        p.nullShare = out.rows ? double(p.nulls) / double(out.rows) : 0.0;
        out.columns.push_back(std::move(p));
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
        // v1.5 Z2: exact when the table is the sample; for a sampled table the sample's estimate stays until
        // countDistinctOfAllRows() (a second, slower step) replaces it
        std::string agg = out.sampled ? "SELECT approx_count_distinct(" + q + ")" : "SELECT count(DISTINCT " + q + ")";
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
        if (!out.sampled) {
            p.distinctLo = p.distinctHi = p.distinct;
            p.distinctExact = true;
        }
        if (text) {
            p.avgLength = readDouble(chunk, 1, 0);
            p.avgWords = readDouble(chunk, 2, 0);
            p.looksLikeText = looksLikeFreeText(p.avgLength, p.avgWords, p.distinct);
        }
        if (!(num || time)) continue;
        p.min = readString(chunk, 1, 0);
        p.max = readString(chunk, 2, 0);
        if (p.min.empty()) continue;  // no (finite) values in the sample
        double lo = static_cast<const double*>(duckdb_vector_get_data(chunk.vector(3)))[0];
        double hi = static_cast<const double*>(duckdb_vector_get_data(chunk.vector(4)))[0];
        // v1.5 Z1: the range is the exact one of all rows; the histogram counts the sample over that range
        if (!out.sampled) {
            p.minMaxExact = true;  // the sample is the whole table
        } else if (const auto& [emin, emax] = exact->minMax[index]; !emin.empty() && !emax.empty()) {
            const auto asNumber = [&](const std::string& text) {  // the bin axis: the number, or epoch seconds
                const std::string v = "CAST(" + quoteLiteral(text) + " AS " + p.type + ")";
                return queryDouble(conn, "SELECT CAST(" + (time ? "epoch(" + v + ")" : v) + " AS DOUBLE)", exec);
            };
            auto r = asNumber(emin), s = asNumber(emax);
            if (r && s && *r <= lo && *s >= hi) {
                p.min = emin, p.max = emax, p.minMaxExact = true;
                lo = *r, hi = *s;
            }
        }
        if (bins <= 1) continue;  // the data checks: no histogram wanted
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
