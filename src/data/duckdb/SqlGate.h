#pragma once

// SQL gate for assistant-written queries (docs/AI_FEATURES.md §6.3 A1, release-blocking).
// A query passes only if:
//   1. it is exactly one statement (duckdb_extract_statements);
//   2. the statement is a SELECT (duckdb_prepared_statement_type);
//   3. every relation it reads is an allowed catalog dataset or a CTE of the same query: the
//      parsed form (json_serialize_sql) is walked, and any table function (read_csv, read_parquet,
//      glob, ...), file path, other schema or catalog, or unknown table is rejected.
// The gate never runs the query. runGatedQuery() checks it, then runs it with a row limit.

#include <set>
#include <string>
#include <vector>

#include "core/Status.h"
#include "data/duckdb/DuckDb.h"

namespace eda::data {

struct GateVerdict {
    bool allowed = false;
    std::string reason;                   // why it was refused (user-readable)
    std::vector<std::string> relations;   // the catalog relations the query reads
};

// `allowedRelations`: relation names as the catalog stores them, with or without quotes
// (ds_3 or "ds_3"); compared case-insensitively.
GateVerdict checkReadOnlyQuery(Connection& conn, const std::string& sql, const std::set<std::string>& allowedRelations);

// Checks, then runs `SELECT * FROM (<sql>) LIMIT <rowLimit>`; a refused query returns
// InvalidArgument with the reason ("Query refused: ...").
Result<QueryResult> runGatedQuery(Connection& conn, const std::string& sql, const std::set<std::string>& allowedRelations,
                                  std::uint64_t rowLimit, const ExecuteOptions& exec = {});

// A condition the user wrote (v1.2c labelling rules), which is later put as "(condition)" into other
// statements. It must be one expression of type BOOLEAN over the columns of `relation`, computed from
// each row alone and always with the same result: no second statement, comment, subquery, aggregate,
// window or star, and no function that is not deterministic (random(), now()) or that reaches outside
// the data. Like checkReadOnlyQuery, it never runs the condition.
Status checkRowCondition(Connection& conn, const std::string& condition, const std::string& relation, const ExecuteOptions& exec = {});

}  // namespace eda::data
