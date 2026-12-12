#pragma once
// v1.2a: the `join.tables` recipe step. Two datasets are joined on the key columns the user chose
// (at least one pair, never implied) and the result is a new dataset; both inputs are unchanged.
//
// Rules: a row with a missing key (NULL, or NaN in a number) never matches. Both columns of a pair
// must hold the same kind of value; text is never converted to numbers. The rows come out in the
// order of the left dataset, then of the right one, whatever the number of threads (later steps
// refer to rows by position). Output columns: all columns of the left dataset, then those of the
// right one without its keys; a name that is taken gets "_right". When rows without a left match
// are kept (right, full), the key columns hold the key of the side that has one.
//
// v1.2b: with `asof` the rows are matched by time instead of by equal time values: each row of the
// left dataset gets the last row of the right one at or before its time ("backward"; "forward" =
// the first one at or after), of the same group when equality keys are given, and not further away
// than the tolerance (0 = no limit). All rows of the left dataset are kept ("left") or only those
// with a match ("inner"); a row of the right dataset that shares group and time with an earlier one
// is not used, so the result never depends on the number of threads. Unlike an equality key, the
// right time column stays in the result (it shows which row was matched).
//
// `previewJoin` counts exactly, before the join runs, how many rows it makes: from the rows per key
// of each side, so also when the join itself would be huge. Qt-free; run inside a job.

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/duckdb/DuckDb.h"

namespace eda::data::transform {

struct AsOfSpec {
    std::string leftTime, rightTime;  // time columns (the same kind: both with or both without a time zone, or dates)
    std::string direction = "backward";  // backward | forward
    double toleranceSeconds = 0;         // 0 = no limit
};

struct JoinSpec {
    std::string type = "left";                              // inner | left | right | full (as-of: left | inner)
    std::vector<std::pair<std::string, std::string>> keys;  // left column = right column (as-of: may be empty)
    std::optional<AsOfSpec> asof;
};

inline constexpr int kMaxJoinKeys = 4;

// Can the two columns (DuckDB types) be one key pair?
bool joinKeyTypesMatch(const std::string& leftType, const std::string& rightType);
Status validateJoinSpec(const JoinSpec& spec, const DatasetInfo& left, const DatasetInfo& right);
// The SELECT of the joined dataset (validates first).
Result<std::string> joinSelectSql(const JoinSpec& spec, const DatasetInfo& left, const DatasetInfo& right);

enum class JoinCardinality { NoMatch, OneToOne, OneToMany, ManyToOne, ManyToMany };  // left to right, of the rows that match

struct JoinSide {
    std::uint64_t rows = 0;
    std::uint64_t missingKey = 0;  // rows with a missing key (they never match)
    std::uint64_t matched = 0;     // rows with at least one match
    std::uint64_t repeated = 0;    // rows with more than one match
};

struct JoinPreview {
    JoinSide left, right;
    std::uint64_t matches = 0;     // pairs of rows (the rows of an inner join)
    std::uint64_t resultRows = 0;  // rows of the new dataset
    JoinCardinality cardinality = JoinCardinality::NoMatch;
    double medianGapSeconds = 0;        // as-of: median distance between a row and its match, before the tolerance applies
    std::vector<std::string> warnings;  // full sentences, most important first
};
Result<JoinPreview> previewJoin(Connection& conn, const JoinSpec& spec, const DatasetInfo& left, const DatasetInfo& right,
                                const ExecuteOptions& exec = {});

// v1.2b: does a time column without a time zone show a clock change? Sentences; empty = nothing found.
// (Columns with a time zone, dates and data that is not sampled at least hourly are not checked.)
Result<std::vector<std::string>> diagnoseTimeColumn(Connection& conn, const DatasetInfo& d, const std::string& column,
                                                    const ExecuteOptions& exec = {});

}  // namespace eda::data::transform
