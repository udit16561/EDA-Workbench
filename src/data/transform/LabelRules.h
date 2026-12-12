#pragma once
// v1.2c: weak supervision (docs/LABEL_AND_IMPROVE.md §5). Two recipe steps, each a new dataset version
// with the same rows in the same order:
//   label.functions  labelling rules vote on every row (or abstain). New columns:
//                      weak_label   the label with the most votes; missing on a tie or without a vote
//                      weak_margin  (votes of the first - votes of the second label) / all votes:
//                                   1 = all agree, 0 = tie, missing = no vote
//                      weak_rules   the rules that voted, "rule: label; rule: label"
//                      final_label  the reviewed label if there is one, else weak_label
//   label.rows       a person's decisions on single rows (reviewed_label; final_label follows).
// A row is its position (rowid) plus a checksum of its content, so a decision is never put on
// another row when the data changed. Qt-free; run inside a job.

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/duckdb/DuckDb.h"

namespace eda::data::transform {

inline constexpr const char* kWeakLabel = "weak_label";
inline constexpr const char* kWeakMargin = "weak_margin";
inline constexpr const char* kWeakRules = "weak_rules";
inline constexpr const char* kFinalLabel = "final_label";
inline constexpr const char* kReviewedLabel = "reviewed_label";

struct LabelRule {
    std::string name;                 // unique
    std::string kind;                 // values | pattern | sql
    std::string column;               // values, pattern
    std::vector<std::string> values;  // values: the column is one of these (numbers or texts)
    std::string pattern;              // pattern: a regular expression (RE2) found in the text; case is ignored
    std::string condition;            // sql: a condition on one row (checkRowCondition)
    std::string label;                // the vote
};

inline constexpr int kMaxLabelRules = 30;
inline constexpr int kMaxRuleValues = 200;
inline constexpr int kMaxLabelLength = 100;
inline constexpr int kMaxReviewedRows = 5000;  // per label.rows step

// What can be checked without the database.
Status validateLabelRules(const std::vector<LabelRule>& rules, const DatasetInfo& base);
// Also the patterns and conditions. Must pass before the SELECT below is run.
Status checkLabelRules(Connection& conn, const std::vector<LabelRule>& rules, const DatasetInfo& base, const ExecuteOptions& exec = {});
// Columns of an earlier run are replaced; a single column with one of these names is refused.
Result<std::string> labelRulesSelectSql(const std::vector<LabelRule>& rules, const DatasetInfo& base);
// Does the dataset have the four columns of label.functions?
bool hasRuleLabels(const DatasetInfo& base);

struct RuleStats {
    std::uint64_t votes = 0;      // coverage
    std::uint64_t overlaps = 0;   // rows where another rule votes too
    std::uint64_t conflicts = 0;  // rows where another rule votes for another label
    std::uint64_t judged = 0;     // votes on reviewed rows ...
    std::uint64_t correct = 0;    // ... that agree with the review
};
struct LabelRuleReport {
    std::uint64_t rows = 0;
    std::uint64_t covered = 0;     // at least one vote
    std::uint64_t conflicted = 0;  // votes for different labels
    std::uint64_t tied = 0;        // ... without a winner
    std::uint64_t judged = 0, correct = 0;  // weak_label on reviewed rows
    std::vector<RuleStats> rules;           // same order as the rules
    // [i][j], i != j: rows where both vote / vote for different labels. Both are symmetric.
    std::vector<std::vector<std::uint64_t>> overlap, conflict;
    std::vector<std::pair<std::string, std::uint64_t>> labels;  // weak_label counts, by label
};
// Counts of the rules on all rows (checks the rules first).
Result<LabelRuleReport> labelRuleReport(Connection& conn, const std::vector<LabelRule>& rules, const DatasetInfo& base,
                                        const ExecuteOptions& exec = {});

// ---- review
struct ReviewDecision {
    std::int64_t row = 0;  // rowid
    std::string check;     // checksum of the row's content
    std::string label;     // empty = remove the reviewed label
};
struct ReviewItem {
    std::int64_t row = 0;
    std::string check;
    std::string reason;      // conflict | group | none | agree
    std::string weakLabel;   // empty = none
    std::string groupLabel;  // what most labelled rows of its text group have; empty = none
    std::string rules;
    double margin = -1;      // -1 = no vote
    std::vector<std::pair<std::string, std::string>> values;  // the columns, without the label columns
};
struct ReviewQueue {
    std::uint64_t open = 0;      // rows without a reviewed label
    std::uint64_t reviewed = 0;
    std::vector<ReviewItem> items;    // the most uncertain open rows
    std::vector<std::string> labels;  // labels in use, at most 200
};
// Order: rules that disagree (smallest margin first), rows unlike the majority of their text group,
// rows without a vote, the rest; then the text outlier score (if any), then a fixed shuffle.
// Needs a dataset made by label.functions.
Result<ReviewQueue> reviewQueue(Connection& conn, const DatasetInfo& base, int limit, const ExecuteOptions& exec = {});

Status validateReview(const std::vector<ReviewDecision>& decisions, const DatasetInfo& base);
Result<std::string> reviewSelectSql(const std::vector<ReviewDecision>& decisions, const DatasetInfo& base);
// How many decisions do not fit the data any more (their row is missing or different)?
Result<std::uint64_t> staleDecisions(Connection& conn, const std::vector<ReviewDecision>& decisions, const DatasetInfo& base,
                                     const ExecuteOptions& exec = {});

}  // namespace eda::data::transform
