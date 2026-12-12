#pragma once
// Helpers shared by Rules.cpp and the domain packs. Not part of the public interface.

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

#include "data/duckdb/DuckDb.h"

namespace eda::data::rules::detail {

inline std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}
inline bool has(const std::string& s, const char* k) { return lower(s).find(k) != std::string::npos; }

inline bool isNumericType(const std::string& t) {
    static const char* kinds[] = {"TINYINT", "SMALLINT", "INTEGER", "BIGINT", "HUGEINT", "FLOAT", "DOUBLE", "REAL",
                                  "UTINYINT", "USMALLINT", "UINTEGER", "UBIGINT"};
    for (const char* k : kinds) {
        if (t == k) return true;
    }
    return t.rfind("DECIMAL", 0) == 0;
}

inline std::string num(double v) {
    char b[64];
    std::snprintf(b, sizeof b, "%.17g", v);
    return b;
}
inline std::string fmt(double v, int prec = 1) {
    char b[64];
    std::snprintf(b, sizeof b, "%.*f", prec, v);
    return b;
}
inline std::string thousands(std::uint64_t v) {
    std::string s = std::to_string(v), out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (i && (s.size() - i) % 3 == 0) out += ',';
        out += s[i];
    }
    return out;
}

inline std::string q(const std::string& c) { return quoteIdentifier(c); }
inline std::string x(const std::string& c) { return "CAST(" + q(c) + " AS DOUBLE)"; }
// NULL for NaN and infinite values: stddev() and corr() fail on them.
inline std::string finite(const std::string& c) { return "(CASE WHEN isfinite(" + x(c) + ") THEN " + x(c) + " END)"; }

// One result row as doubles (NULL -> NaN); every selected value must be a DOUBLE.
inline Result<std::vector<double>> row(Connection& conn, const std::string& sql, const ExecuteOptions& exec) {
    EDA_ASSIGN_OR_RETURN(QueryResult qr, execute(conn, sql, exec));
    EDA_ASSIGN_OR_RETURN(DataChunk c, qr.fetchChunk());
    std::vector<double> out;
    if (!c.valid() || c.size() == 0) return out;
    for (std::uint64_t i = 0; i < c.columnCount(); ++i) {
        duckdb_vector v = c.vector(i);
        duckdb_logical_type type = duckdb_vector_get_column_type(v);
        const bool isDouble = duckdb_get_type_id(type) == DUCKDB_TYPE_DOUBLE;
        duckdb_destroy_logical_type(&type);
        if (!isDouble) return Status{ErrorCode::Internal, "a data check returned a column that is not DOUBLE: cast it in the query"};
        std::uint64_t* validity = duckdb_vector_get_validity(v);
        if (validity && !duckdb_validity_row_is_valid(validity, 0)) {
            out.push_back(std::numeric_limits<double>::quiet_NaN());
            continue;
        }
        out.push_back(static_cast<const double*>(duckdb_vector_get_data(v))[0]);
    }
    return out;
}

}  // namespace eda::data::rules::detail
