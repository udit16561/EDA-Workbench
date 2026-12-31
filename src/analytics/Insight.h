#pragma once
// v1.5 L2: the analyst's catalogue. Generic column roles (domain-free: a measure, a count, a rate, an outcome,
// an entity, time, a group, a condition, a place, a direction, free text, ignore), detected from names, types,
// units and values and confirmed by the user once per dataset; small vocabulary packs give the roles the user's
// words ("revenue" is a measure of money, "patient" an entity) and never change an analysis. The tools are
// typed and deterministic: each runs DuckDB aggregates (no rows reach the app), returns its numbers with a
// result id the answer cites, a table for its chart and the statistical notes (sample size, missing values,
// approximations, units, "correlation is not causation", Simpson's paradox, randomisation). Qt-free; run inside
// a job. docs/ANALYST.md describes every tool.

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/duckdb/DuckDb.h"

namespace eda::analytics::insight {

enum class Role { Measure, Count, Rate, Outcome, Entity, Record, Time, Group, Condition, Location, Direction, Text, Ignore };
const char* roleId(Role r);  // measure, count, rate, outcome, entity, record, time, group, condition, location, direction, text, ignore
std::optional<Role> roleFromId(const std::string& id);
const std::vector<Role>& allRoles();
const char* roleTitle(Role r);  // "Measure", "Outcome / target", ...

enum class OutcomeKind { None, Binary, Categorical, Numeric };
const char* outcomeKindId(OutcomeKind k);  // none, binary, categorical, numeric

struct RoleColumn {
    std::string name, type;
    Role role = Role::Ignore;
    std::string unit;                         // "EUR", "°C", "%", "days", "money"; "" = none found
    OutcomeKind outcome = OutcomeKind::None;  // role Outcome
    std::string positive;                     // binary outcome: the value counted as the event ("1", "yes", "churned")
    std::string parent;                       // hierarchy: the coarser group (city -> region)
    std::string label;                        // the vocabulary pack's word for it ("money", "patient"); wording only
    std::uint64_t distinct = 0;               // in the detection sample
    std::string why;                          // how it was detected (shown in the roles dialog)
};

struct RoleCard {
    std::vector<RoleColumn> columns;
    std::string vocabulary = "general";  // the pack chosen from the column names (labels only)
    std::string timeGrain;               // hour, day, week, month ("" without a time column)
    std::uint64_t rows = 0;
    bool confirmed = false;  // the user looked at the roles (saved in the project)
    const RoleColumn* find(const std::string& name) const;
    std::vector<std::string> of(Role r) const;  // in dataset order
};

// Roles from a 100,000-row sample and the column names. Deterministic.
Result<RoleCard> detectRoles(data::Connection& conn, const data::DatasetInfo& ds, const data::ExecuteOptions& exec = {});
// The user's choices (column -> role id, and the outcome's positive value) over a detected card.
void applyOverrides(RoleCard& card, const std::vector<std::pair<std::string, std::string>>& roles, const std::string& positiveOf = {},
                    const std::string& positive = {});

// Vocabulary packs: words in column names -> a generic role and the pack's label. Chosen by the most hits.
struct VocabWord {
    const char* word;
    Role role;
    const char* label;
};
struct VocabPack {
    const char* id;
    const char* title;
    std::vector<VocabWord> words;
};
const std::vector<VocabPack>& vocabularies();  // general, business, operations, experiments, people, health, logs
const VocabPack* vocabulary(const std::string& id);

// ---- the catalogue ----------------------------------------------------------------------------------------
// One call. Columns are names of the dataset; `measure` may be empty for counts of rows.
struct Call {
    std::string tool;     // one of toolIds()
    std::string measure;  // distribution, ranking, compare, time_trend, what_changed, location
    std::string group;    // ranking, compare, distribution (by), what_changed (by), lifecycle (by)
    std::string outcome;  // drivers, compare (a rate), lifecycle (the event)
    std::string x, y;     // relationship
    std::string time;     // time_trend, lifecycle, what_changed (periods)
    std::string entity;   // lifecycle, compare (paired)
    std::string column;   // text_terms, location (place), lifecycle (a duration column)
    std::string a, b;     // compare / what_changed: the two levels or periods ("" = chosen by the tool)
    std::string grain;    // time_trend: hour, day, week, month, quarter, year ("" = the card's)
    std::string agg;      // ranking/time_trend: sum, avg, count ("" = by the role)
    std::vector<std::string> controls;  // relationship: partial correlation; correlations: the measures
    int n = 10;                         // ranking: top N
    bool operator==(const Call&) const = default;
};
const std::vector<std::string>& toolIds();  // distribution ranking compare relationship correlations drivers time_trend lifecycle what_changed segments location text_terms
std::string toolTitle(const std::string& tool);
// Column names exist and fit the tool (a measure is numeric, a time a time...). The reason when not.
Status validate(const Call& call, const RoleCard& card, const data::DatasetInfo& ds);

struct Number {
    std::string key;  // "mean", "r", "share_top1", ...
    double value = 0;
    std::string unit;  // "%" for shares already x100, a column's unit, "" for plain numbers
};

struct Insight {
    std::string id;     // "r1", "r2"... (the answer cites them)
    std::string tool, title;
    std::vector<std::string> columns;  // the columns it read
    // the chart: a kind of the gallery (histogram, column, pareto, line, waterfall, combo) or "matrix" (heatmap
    // table) or "survival" (step lines); categories x series values
    std::string chart;
    std::string xLabel, yLabel;
    std::vector<std::string> categories, series;
    std::vector<std::vector<double>> values;  // [series][category]
    std::vector<double> bandLo, bandHi;       // first series: 95 % interval or quartiles per category
    bool timeAxis = false, numberAxis = false;
    std::vector<std::string> rowLabels;  // chart "matrix": rows (categories are its columns), values[row][col]
    std::vector<Number> numbers;
    std::vector<std::string> notes;  // statistical care, one sentence each
    std::string summary;             // one or two plain sentences with the main numbers (the model-free answer)
    std::uint64_t rowsUsed = 0;
    bool approx = false;     // some number is ≈ (a sample or a t-digest); its note says how
    std::string action;      // "discover.clusters", "discover.anomalies", "text.health" ("" = none)
    bool causal = false;     // the result is about a relationship: the causation note is attached
    const Number* number(const std::string& key) const;
};

Result<Insight> run(data::Connection& conn, const data::DatasetInfo& ds, const RoleCard& card, const Call& call, const std::string& id,
                    const data::ExecuteOptions& exec = {});

// Without a model: the tools picked from the confirmed roles (distribution of the key measures, the outcome's
// drivers, time behaviour, the top groups), at most `max`.
std::vector<Call> autoInsights(const RoleCard& card, std::size_t max = 6);

// The planner without a model (Off, and the fallback when a model's plan is invalid): the question's words
// matched to column names and the vocabulary, the tools by the kind of question. `clarify` is set (with
// choices) when a term matches two columns equally well.
struct Plan {
    std::vector<Call> calls;
    std::string clarify;               // one short question ("By 'performance' do you mean score or time_to_finish?")
    std::vector<std::string> choices;  // column names
    std::string reason;                // why these tools (shown under the answer)
};
Plan rulePlan(const std::string& question, const RoleCard& card);
// Columns of the card ranked by how well their name and label match the question's words (best first, score > 0).
std::vector<std::pair<std::string, double>> matchColumns(const std::string& question, const RoleCard& card);

// Benjamini-Hochberg adjusted p-values, in the given order.
std::vector<double> benjaminiHochberg(const std::vector<double>& p);

}  // namespace eda::analytics::insight
