#pragma once
// v1.1 C4: validation rules for a dataset (Data > Validation rules…). Per column: the type (checked
// by family: whole number, decimal number, text, true/false, date, timestamp), "no missing values",
// an inclusive min/max for numbers, "no repeated values" and a list of allowed text values. DuckDB
// checks them (missing = NULL, or NaN in a FLOAT/DOUBLE column, as in pandas); the same rules are
// exported as a pandera schema (schema.py) and a check script (check.py) that give the same
// failures on the same data. `--run` applies the project's rules to the datasets it makes.
// A column whose type does not match is reported once ("type"); its other rules are not checked.
// Qt-free; run in a job.

#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "data/catalog/DatasetCatalog.h"
#include "data/duckdb/DuckDb.h"

namespace eda::analytics::validation {

inline constexpr int kSuggestAllowedMax = 20;  // Suggest lists the values of a category column with at most this many
inline constexpr int kMaxAllowed = 1000;       // allowed values per column
inline constexpr int kExamples = 5;            // failing values shown per failure
inline constexpr const char* kSchemaFile = "schema.py";
inline constexpr const char* kCheckFile = "check.py";

// Type family of a DuckDB type. TIMESTAMP WITH TIME ZONE, lists, structs, … are "other": their type
// is checked natively only (the pandera schema has no dtype for them).
enum class Kind { Integer, Decimal, Text, Boolean, Date, Timestamp, Other };
Kind kindOf(const std::string& duckdbType);
const char* toString(Kind kind);  // whole number, decimal number, text, true/false, date, timestamp, other

struct ColumnRule {
    std::string column;
    std::string type;  // DuckDB type the rule was made for; checked by family
    bool notNull = false;
    std::optional<double> min, max;    // inclusive; numbers only
    bool unique = false;               // no non-missing value twice
    std::vector<std::string> allowed;  // text only; empty = any value
};

struct RuleSet {
    std::string dataset;  // the dataset's name (a recipe's dataset name in --run)
    std::vector<ColumnRule> columns;
};

// Rule set errors: no dataset name, a column twice or with an empty name, min > max, a non-finite
// limit, limits on a column that is not a number, allowed values on one that is not text, too
// many allowed values.
Status validateRules(const RuleSet& rules);

struct Failure {
    std::string column;
    std::string check;  // column (missing), type, not_null, range, unique, allowed
    std::uint64_t rows = 0;  // rows that fail (type and column: every row)
    std::string message;     // one plain sentence
    std::vector<std::string> examples;  // up to kExamples distinct failing values
};

struct CheckResult {
    std::uint64_t rows = 0;
    int rules = 0;  // checks run: one per column (present, with its type), one per not-null, range, unique and allowed rule
    std::vector<Failure> failures;  // in rule order
    bool passed() const { return failures.empty(); }
};

// Checks `relation` (a quoted relation name or a table function such as read_parquet('…')).
Result<CheckResult> check(data::Connection& conn, const std::string& relation, const std::vector<data::ColumnInfo>& columns,
                          const RuleSet& rules, const data::ExecuteOptions& exec = {});

// What Suggest from data starts from.
struct SuggestHints {
    std::set<std::string> ids;         // id columns: "no repeated values" when they have none now
    std::set<std::string> categories;  // text categories: their values when there are at most kSuggestAllowedMax
    std::map<std::string, std::pair<double, double>> limits;  // the project's column limits (infinite = open)
};
// Every column with its type; "no missing values" where there are none now; the user's limits;
// see SuggestHints. Nothing else is guessed.
Result<RuleSet> suggest(data::Connection& conn, const data::DatasetInfo& info, const SuggestHints& hints,
                        const data::ExecuteOptions& exec = {});

// The pandera schema (schema.py: SCHEMA, a pandera.pandas.DataFrameSchema) and the check script
// (check.py <file.parquet|.csv> [--json result.json]; exit 0 = pass, 1 = a rule failed, 2 = the file
// could not be read). `appVersion` is written in the header comment.
std::string panderaSchema(const RuleSet& rules, const std::string& appVersion);
std::string checkScript(const RuleSet& rules);

// "x: 3 rows have no value" style lines, for the console and the report.
std::string summaryLine(const Failure& f);

}  // namespace eda::analytics::validation
