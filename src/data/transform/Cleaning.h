#pragma once
// v1.1b: the `clean.column` recipe step. One column of the base dataset is cleaned and the result
// is a new dataset version (the base is unchanged). Five actions:
//   sentinel      the listed values (numbers, or texts such as "n/a") become missing (NULL)
//   unit          the numbers are converted between two units of the same kind (degC to degF, ...)
//   outlier_flag  a new column "<column>_outlier" is true where a value is an outlier; nothing is removed
//   spelling      category spellings are replaced one by one (mapping), e.g. "oslo " -> "Oslo"
//   mask          personal data hidden (AI week part 2, privacy): method "pseudonym" replaces each value by a
//                 stable code ("id_" + 12 hex characters of its MD5), so equal values stay equal for joins and
//                 counts; "redact" replaces every value by "***". Missing values stay missing.
// `cleanCounts` gives the numbers before and after, for the dialog and the status line.
// Qt-free; run inside a job.

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/duckdb/DuckDb.h"

namespace eda::data::transform {

struct CleanSpec {
    std::string action;                  // sentinel | unit | outlier_flag | spelling
    std::string column;
    std::vector<std::string> values;     // sentinel: numbers (numeric column) or texts (text column)
    std::string fromUnit, toUnit;        // unit
    std::string method = "iqr";          // outlier_flag: iqr | zscore; mask: pseudonym | redact
    double k = 1.5;                      // outlier_flag: IQR factor, or number of standard deviations
    std::vector<std::pair<std::string, std::string>> mapping;  // spelling: from -> to
};

inline constexpr int kMaxSentinels = 50;
inline constexpr int kMaxSpellings = 500;

Status validateCleanSpec(const CleanSpec& spec, const DatasetInfo& base);
// The SELECT of the cleaned dataset (validates first).
Result<std::string> cleanSelectSql(const CleanSpec& spec, const DatasetInfo& base);
// Name of the column outlier_flag adds.
std::string outlierColumnName(const std::string& column);

struct CleanCounts {
    std::uint64_t rows = 0;      // rows of the dataset
    std::uint64_t affected = 0;  // values (rows) that change
    std::string before, after;   // short texts, e.g. "12 missing" / "512 missing"
};
Result<CleanCounts> cleanCounts(Connection& conn, const CleanSpec& spec, const DatasetInfo& base, const ExecuteOptions& exec = {});

// Units, in groups of the same kind (only units of one group convert into each other).
struct UnitGroup {
    std::string kind;
    std::vector<std::string> units;
};
const std::vector<UnitGroup>& unitGroups();

// Spellings of the same category that differ only in case, surrounding spaces, "-" or "_" (the
// check "Different spellings"): each less common one maps to the most common one.
Result<std::vector<std::pair<std::string, std::string>>> suggestSpellings(Connection& conn, const DatasetInfo& base, const std::string& column,
                                                                        const ExecuteOptions& exec = {});

// Frequent "no data" codes found in the column (numbers or placeholder texts), most frequent first.
Result<std::vector<std::string>> suggestSentinels(Connection& conn, const DatasetInfo& base, const std::string& column, const ExecuteOptions& exec = {});

}  // namespace eda::data::transform
