#include "data/catalog/Approx.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace eda::data::approx {

namespace {

constexpr double kZ95 = 1.959963984540054;

std::string thousands(double v, int decimals) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.*f", decimals, std::abs(v));
    std::string s = buf, frac;
    if (const auto dot = s.find('.'); dot != std::string::npos) frac = s.substr(dot), s.resize(dot);
    for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(std::size_t(i), ",");
    return (v < 0 ? "-" : "") + s + frac;
}

std::string sampled(const std::string& relation, std::uint64_t rows, std::uint64_t seed) {
    return "(SELECT * FROM " + relation + " USING SAMPLE reservoir(" + std::to_string(rows) + " ROWS) REPEATABLE (" + std::to_string(seed) + "))";
}

Result<std::vector<double>> row(Connection& conn, const std::string& sql, const ExecuteOptions& exec) {
    EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, sql, exec));
    EDA_ASSIGN_OR_RETURN(DataChunk chunk, qr.fetchChunk());
    std::vector<double> out;
    if (!chunk.valid() || chunk.size() == 0) return out;
    for (std::uint64_t c = 0; c < chunk.columnCount(); ++c) {
        duckdb_vector v = chunk.vector(c);
        std::uint64_t* validity = duckdb_vector_get_validity(v);
        const bool valid = !validity || duckdb_validity_row_is_valid(validity, 0);
        out.push_back(valid ? static_cast<const double*>(duckdb_vector_get_data(v))[0] : NAN);
    }
    return out;
}

}  // namespace

std::string label(const Value& v, int decimals) {
    if (v.exact) return thousands(v.value, decimals);
    const double half = (v.hi - v.lo) / 2;
    std::string s = "≈ " + thousands(v.value, decimals) + " (±";
    if (v.value != 0 && v.sampleRows == 0 && v.method.rfind("HyperLogLog", 0) == 0) {
        char pct[32];
        std::snprintf(pct, sizeof pct, "%.1f %%", 100.0 * half / std::abs(v.value));
        s += pct;
    } else {
        s += thousands(half, decimals);
    }
    s += ", 95 %";
    if (v.sampleRows) s += "; from a sample of " + thousands(double(v.sampleRows), 0) + " rows";
    return s + ")";
}

std::string distinctHllSql(const std::string& relation, const std::string& expr) {
    // register = top 14 bits of the 64-bit hash; rank = 1 + leading zeros of the other 50 bits (51 for zero).
    // floor(log2(w)) can round up just below a power of two, so the shift checks it.
    const std::string w = "(x & 1125899906842623::UBIGINT)";  // 2^50 - 1
    const std::string k0 = "CAST(floor(log2(" + w + ")) AS INTEGER)";
    const std::string k = "(" + k0 + " - CASE WHEN (1::UBIGINT << " + k0 + ") > " + w + " THEN 1 ELSE 0 END)";
    const std::string rank = "CASE WHEN " + w + " = 0 THEN 51 ELSE 50 - " + k + " END";
    return "SELECT CAST(count(*) AS DOUBLE), CAST(coalesce(sum(pow(2.0, -r)), 0) AS DOUBLE) FROM (SELECT b, max(r) AS r FROM (SELECT x >> 50 AS b, " + rank +
           " AS r FROM (SELECT hash(" + expr + ") AS x FROM " + relation + " WHERE (" + expr + ") IS NOT NULL)) GROUP BY b)";
}

Result<Value> distinctHll(Connection& conn, const std::string& relation, const std::string& expr, const ExecuteOptions& exec) {
    EDA_ASSIGN_OR_RETURN(auto r, row(conn, distinctHllSql(relation, expr), exec));
    const double m = double(1 << kHllBits);
    const double used = r.size() == 2 ? r[0] : 0, z = (r.size() == 2 ? r[1] : 0) + (m - used);
    double e = (0.7213 / (1 + 1.079 / m)) * m * m / z;
    if (e <= 2.5 * m && used < m) e = m * std::log(m / (m - used));  // small range: linear counting
    Value v;
    v.value = std::round(e);
    v.lo = std::max(used, std::floor(e * (1 - kHllRelError95)));
    v.hi = std::ceil(e * (1 + kHllRelError95));
    v.method = "HyperLogLog, 16,384 registers, all rows";
    if (used == 0) v.value = v.lo = v.hi = 0, v.exact = true;
    return v;
}

Result<Value> distinctExact(Connection& conn, const std::string& relation, const std::string& expr, const ExecuteOptions& exec) {
    // a grouped aggregate, so DuckDB can spill it (count(DISTINCT) inside one aggregate could not at 100M rows)
    EDA_ASSIGN_OR_RETURN(double n, queryDouble(conn, "SELECT CAST(count(*) AS DOUBLE) FROM (SELECT " + expr + " AS v FROM " + relation + " WHERE (" + expr +
                                                         ") IS NOT NULL GROUP BY 1)",
                                               exec));
    Value v;
    v.value = v.lo = v.hi = n;
    v.exact = true;
    v.method = "exact count, all rows";
    return v;
}

std::string quantileSql(const std::string& x, double q, std::uint64_t rows) {
    std::string p = std::to_string(std::clamp(q, 0.0, 1.0));
    return exactQuantiles(rows) ? "CAST(quantile_cont(" + x + ", " + p + ") AS DOUBLE)"
                                : "CAST(approx_quantile(CAST(" + x + " AS DOUBLE), " + p + ") AS DOUBLE)";
}

Result<std::vector<Value>> quantiles(Connection& conn, const std::string& relation, const std::string& expr, const std::vector<double>& qs,
                                     const ExecuteOptions& exec) {
    std::string sql = "SELECT ";
    for (std::size_t i = 0; i < qs.size(); ++i)
        for (double q : {qs[i] - kQuantileRankError, qs[i], qs[i] + kQuantileRankError})
            sql += std::string(sql.size() > 7 ? ", " : "") + "CAST(approx_quantile(CAST(" + expr + " AS DOUBLE), " + std::to_string(std::clamp(q, 0.0, 1.0)) +
                   ") AS DOUBLE)";
    EDA_ASSIGN_OR_RETURN(auto r, row(conn, sql + " FROM " + relation + " WHERE isfinite(CAST(" + expr + " AS DOUBLE))", exec));
    std::vector<Value> out;
    for (std::size_t i = 0; i < qs.size() && 3 * i + 2 < r.size(); ++i) {
        Value v;
        v.lo = r[3 * i], v.value = r[3 * i + 1], v.hi = r[3 * i + 2];
        v.method = "t-digest, all rows (±0.5 percentile points)";
        out.push_back(v);
    }
    return out;
}

Result<Value> sampleMean(Connection& conn, const std::string& relation, const std::string& expr, std::uint64_t sampleRows, std::uint64_t seed,
                         const ExecuteOptions& exec) {
    EDA_ASSIGN_OR_RETURN(double total, queryDouble(conn, "SELECT CAST(count(*) AS DOUBLE) FROM " + relation, exec));
    const bool all = double(sampleRows) >= total;
    const std::string from = all ? relation : sampled(relation, sampleRows, seed);
    EDA_ASSIGN_OR_RETURN(auto r, row(conn, "SELECT CAST(avg(x) AS DOUBLE), CAST(coalesce(stddev_samp(x), 0) AS DOUBLE), CAST(count(x) AS DOUBLE) FROM (SELECT CAST(" +
                                               expr + " AS DOUBLE) AS x FROM " + from + ") WHERE isfinite(x)",
                                     exec));
    Value v;
    if (r.size() < 3 || r[2] == 0) return Status(ErrorCode::InvalidArgument, "no finite values");
    v.value = r[0];
    v.exact = all;
    v.sampleRows = all ? 0 : sampleRows;
    const double fpc = all ? 0 : std::sqrt(std::max(0.0, (total - double(sampleRows)) / std::max(1.0, total - 1)));
    const double half = all ? 0 : kZ95 * r[1] / std::sqrt(r[2]) * fpc;
    v.lo = v.value - half, v.hi = v.value + half;
    v.method = all ? "exact, all rows" : "reservoir sample";
    return v;
}

Result<Value> sampleShare(Connection& conn, const std::string& relation, const std::string& condition, std::uint64_t sampleRows, std::uint64_t seed,
                          const ExecuteOptions& exec) {
    EDA_ASSIGN_OR_RETURN(double total, queryDouble(conn, "SELECT CAST(count(*) AS DOUBLE) FROM " + relation, exec));
    const bool all = double(sampleRows) >= total;
    const std::string from = all ? relation : sampled(relation, sampleRows, seed);
    EDA_ASSIGN_OR_RETURN(auto r, row(conn, "SELECT CAST(count(*) FILTER (WHERE " + condition + ") AS DOUBLE), CAST(count(*) AS DOUBLE) FROM " + from, exec));
    Value v;
    const double n = r.size() == 2 ? r[1] : 0;
    if (n == 0) return Status(ErrorCode::InvalidArgument, "no rows");
    const double p = r[0] / n;
    v.value = p;
    v.exact = all;
    v.sampleRows = all ? 0 : sampleRows;
    if (all) {
        v.lo = v.hi = p;
    } else {  // Wilson score interval: honest near 0 and 1, where the plain interval goes below 0
        const double z2 = kZ95 * kZ95, centre = (p + z2 / (2 * n)) / (1 + z2 / n);
        const double half = kZ95 * std::sqrt(p * (1 - p) / n + z2 / (4 * n * n)) / (1 + z2 / n);
        v.lo = std::max(0.0, centre - half), v.hi = std::min(1.0, centre + half);
    }
    v.method = all ? "exact, all rows" : "reservoir sample, Wilson interval";
    return v;
}

Result<std::vector<TopValue>> topValues(Connection& conn, const std::string& relation, const std::string& expr, int k, std::uint64_t sampleRows,
                                        std::uint64_t seed, const ExecuteOptions& exec) {
    const std::string v = "CAST(" + expr + " AS VARCHAR)";
    // candidates from the sample (3k of them), their counts over all rows in one pass
    EDA_ASSIGN_OR_RETURN(QueryResult cq, execute(conn, "SELECT " + v + " FROM " + sampled(relation, sampleRows, seed) + " WHERE (" + expr +
                                                           ") IS NOT NULL GROUP BY 1 ORDER BY count(*) DESC, 1 LIMIT " + std::to_string(3 * k),
                                                 exec));
    std::string in;
    for (;;) {
        EDA_ASSIGN_OR_RETURN(DataChunk c, cq.fetchChunk());
        if (!c.valid()) break;
        auto* d = static_cast<duckdb_string_t*>(duckdb_vector_get_data(c.vector(0)));
        for (std::uint64_t i = 0; i < c.size(); ++i)
            in += (in.empty() ? "" : ", ") + quoteLiteral(std::string(duckdb_string_t_data(&d[i]), duckdb_string_t_length(d[i])));
    }
    std::vector<TopValue> out;
    if (in.empty()) return out;
    EDA_ASSIGN_OR_RETURN(QueryResult q, execute(conn, "SELECT " + v + ", count(*)::BIGINT FROM " + relation + " WHERE " + v + " IN (" + in +
                                                          ") GROUP BY 1 ORDER BY 2 DESC, 1 LIMIT " + std::to_string(k),
                                                exec));
    for (;;) {
        EDA_ASSIGN_OR_RETURN(DataChunk c, q.fetchChunk());
        if (!c.valid()) break;
        auto* d = static_cast<duckdb_string_t*>(duckdb_vector_get_data(c.vector(0)));
        const auto* n = static_cast<const std::int64_t*>(duckdb_vector_get_data(c.vector(1)));
        for (std::uint64_t i = 0; i < c.size(); ++i) out.push_back({std::string(duckdb_string_t_data(&d[i]), duckdb_string_t_length(d[i])), std::uint64_t(n[i])});
    }
    return out;
}

}  // namespace eda::data::approx
