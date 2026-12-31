#pragma once
// Tier 0 suggestion engine (Phase S, ADR-014, docs/AI_FEATURES.md §3): rules and statistics run as
// DuckDB SQL and produce evidence cards ("suggestions"). Nothing here changes data: a suggestion
// carries a SQL predicate for the affected rows and a proposed action; the UI applies it as a
// recipe step only when the user clicks Apply. Thresholds are the documented initial defaults.
// Qt-free; run inside a job.

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "data/catalog/ColumnProfile.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/duckdb/DuckDb.h"
#include "data/rules/EnergyPack.h"

namespace eda::data::rules {

struct Suggestion {
    std::string id;        // stable dedupe key (kind + dataset relation + column + entity + detail)
    std::string kind;      // one of ruleKinds() or of a domain pack's kinds
    std::string severity;  // info | warning | error
    std::string column;    // main column ("" for row-level checks)
    std::string entity;    // entity value when the finding is per entity
    std::string title;     // one line
    std::string evidence;  // the numbers behind it, one or two sentences
    std::string action;    // what Apply does (applySelectSql), or none: the finding is information only
    // SQL boolean over the dataset's columns (and rowid) selecting the affected rows; kWholeColumn
    // when the finding is about a column, not about rows (no timeline, no period).
    std::string predicate;
    // The same with the dataset's table written as {relation}: stable across sessions (stored in the
    // recipe, hashed into `id`), turned back into SQL by bindPredicate().
    std::string predicateTemplate;
    std::uint64_t rowsAffected = 0;
    std::uint64_t rowsUsed = 0;
    std::string timeFrom, timeTo;  // ISO, the affected period
    std::vector<std::uint64_t> timeline;  // affected rows per time bucket (mini chart); empty without a time column
};
inline constexpr const char* kWholeColumn = "true";

// Column roles: what a column is used for. Detected from its type, name and (when available)
// profile; the user can change every one of them in Project settings.
enum class ColumnRole { None, Timestamp, Group, Target, Measure, Category, Text, Id };
const char* toString(ColumnRole role);  // none, timestamp, group, target, measure, category, text, id
std::optional<ColumnRole> roleFromString(const std::string& name);
// Can a column of this DuckDB type have the role? (a timestamp needs a time type, a measure a number, text a VARCHAR)
bool roleAllowed(ColumnRole role, const std::string& type);

// Column name -> role chosen by the user. Columns the dataset does not have, and roles their type
// does not allow, are ignored.
using RoleOverrides = std::map<std::string, ColumnRole>;

struct Roles {
    std::string time, entity, target;  // the time axis, the group/entity column and the target ("" = none)
    std::vector<std::string> values;      // measures, and the target when it is numeric
    std::vector<std::string> categories;  // categories (also a second group column), and the target when it is not numeric
    std::vector<std::string> texts, ids;
    std::vector<std::pair<std::string, ColumnRole>> columns;  // every column, in dataset order
    ColumnRole of(const std::string& column) const;
};
// With a profile of the same dataset, text and id columns are recognised by their values.
Roles detectRoles(const DatasetInfo& info, const ColumnProfiles* profiles = nullptr);
// detectRoles with the user's choices. Only one column is the group and one the target: a chosen
// column replaces the detected one, which becomes a category or a measure.
Roles resolveRoles(const DatasetInfo& info, const RoleOverrides& overrides, const ColumnProfiles* profiles = nullptr);

struct RuleOptions {
    RoleOverrides roles;
    std::map<std::string, std::pair<double, double>> limits;  // user limits per column (min, max; infinite = open)
    energy::Settings energy;                                  // domain pack, off by default
    double missingShare = 0.005;
    int flatlineIntervals = 6;
    int stuckIntervals = 12;
    double driftDelta = 0.2;
    int maxDriftColumns = 4;   // the drift check joins the table per column
    int maxColumns = 24;       // per-column checks look at the first N columns (bounded cost)
    double constantShare = 0.995;
    int manyCategories = 50;
    double skewness = 3.0;
    double highCorrelation = 0.98;
    double imbalanceRatio = 10.0;
    int timelineBuckets = 48;
    // DST: local-time hours that do not exist (spring) or occur twice (autumn) in the project's time
    // zone, as naive local epoch seconds [from, to). Empty = no time zone configured.
    std::vector<std::pair<double, double>> dstSpring, dstAutumn;
    // v1.5 Z1: called after each rule with its name and time (job progress; the scale bench names a failing rule)
    std::function<void(const std::string&, double)> onStep;
};

struct RuleRun {
    std::vector<Suggestion> suggestions;
    std::vector<std::string> notApplicable;  // "timestamp_gap: no time column", ...
    double ms = 0;
    std::vector<std::pair<std::string, double>> stepMs;  // per rule, in order (the first rule's name labels the section from it)
};

Result<RuleRun> runRules(Connection& conn, const DatasetInfo& info, const RuleOptions& options = {},
                         const ExecuteOptions& exec = {});

// What Apply does, as the SELECT of the new dataset version (base unchanged):
//  flag_rows      -> all columns + a BOOLEAN flag column (true for the affected rows)
//  set_null_where -> `column` set to NULL in the affected rows
//  dedupe_keys    -> identical duplicate rows removed (conflicting duplicates stay, flagged)
//  drop_duplicates -> identical duplicate rows removed
//  drop_column    -> `column` left out
Result<std::string> applySelectSql(const std::string& action, const std::string& predicate, const std::string& column,
                                   const std::string& flagColumn, const DatasetInfo& base);
std::string defaultFlagColumn(const std::string& kind, const std::string& column);
// {relation} -> the dataset's table.
std::string bindPredicate(const std::string& predicateTemplate, const std::string& relation);

// The general rule kinds, in documentation order (domain packs have their own).
const std::vector<std::string>& ruleKinds();

}  // namespace eda::data::rules
