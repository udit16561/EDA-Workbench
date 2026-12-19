#pragma once
// Tier 1 assistant features (docs/AI_FEATURES.md §6, Spike C: Explain and Recommend go, Ask locked).
// The assistant never produces a finding and never changes data. Its input is facts the app
// computed (a suggestion card, a dataset profile), never raw rows; every number it writes must come
// from those facts, or the sentence is not shown (A3). Runs inside a job (blocking, cancellable).

#include <QJsonObject>

#include <string>
#include <vector>

#include <set>

#include "analytics/Audit.h"
#include "analytics/Clusters.h"
#include "analytics/Drift.h"
#include "analytics/ModelAdvisor.h"
#include "analytics/Pipeline.h"
#include "analytics/StatMath.h"
#include "assistant/ChatBackend.h"
#include "assistant/Help.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/rules/Rules.h"
#include "data/transform/TextHealth.h"

namespace eda::assistant {

struct Citation {
    std::string field;  // fact name as cited, e.g. rows_affected
    std::string value;  // its value in the facts, for display next to the text ("" if it quotes a value)
};

// ---- Explain a finding
// The facts of a card: kind, severity, column, entity, title, evidence, rows_affected, rows_used,
// share_pct, period_from, period_to. No SQL, no ids, no rows.
QJsonObject suggestionFacts(const data::rules::Suggestion& s);

struct Explanation {
    bool shown = false;        // false: "could not explain from the evidence"
    std::string text;          // the explanation (citations kept, e.g. "444 [rows_affected]")
    std::vector<Citation> cited;
    std::vector<std::string> rejected;  // what the last attempt got wrong (numbers / citations)
    std::string rejectedText;           // the last rejected answer (diagnostics and logs only, never shown)
    int attempts = 0;          // 1, or 2 after one regeneration
    double ms = 0;
};
// A3: an answer with a number or citation that is not in the facts is regenerated once, naming what
// was wrong; a second failure gives shown = false.
// AI week part 4: the playbook (assets/assistant/playbook.md, built in) starts every system prompt; the
// task's own instructions follow it under "## This task".
int playbookVersion();              // from its first line; 0 when it is missing from the build
const std::string& playbookText();
// v1.3 K3b: the Assistant charter (assets/assistant/charter.md), put before every system prompt by
// the provider: the whole text for cloud providers, the short part between the local markers for
// Local (its 4,096-token context). Comments are removed. Version 0 = missing from the build.
const std::string& charterText();
const std::string& charterLocalText();
int charterVersion();
std::string systemPrompt(const std::string& task);

Result<Explanation> explainSuggestion(IChatBackend& backend, const data::rules::Suggestion& s, const CancellationToken* token);

// ---- Explain a statistics result (the Statistics tab's result card)
// The facts of a card: test, title, data, n, statistic_name, statistic, df, df2, p, p_text, alpha,
// significant, confidence_pct, ci_of, ci_low, ci_high, effect_name, effect, effect_size, summary,
// checks (check, ok, detail) and groups (level, n, mean; at most 12). Numbers rounded to 4
// significant digits, as the card shows them. No rows.
QJsonObject testFacts(const analytics::stats::TestResult& r);
// Same A3 rules as explainSuggestion.
Result<Explanation> explainTestResult(IChatBackend& backend, const analytics::stats::TestResult& r, const CancellationToken* token);

// ---- Explain the model-type choice (Data > Model advisor…, v1.3c)
// The facts the advisor already shows: task, target, validation, rows, inputs (counts), the audit
// items, one entry per model (id, title, why, limits) and, after the comparison, the scores per
// model (mean_test, mean_train, 4 significant digits), the suggested model and its text, and the
// measured audit. `comparison` may be null (before Compare models). No rows, no column values.
QJsonObject modelFacts(const analytics::AdvisorPlan& plan, const analytics::AdvisorFacts& facts, const std::vector<std::string>& chosen,
                       const analytics::ModelComparison* comparison);
// Same A3 rules as explainSuggestion. Explains why a model type fits or does not, from those facts.
Result<Explanation> explainModelChoice(IChatBackend& backend, const QJsonObject& facts, const CancellationToken* token);

// ---- AI week part 4 (W4d): the data audit and the pipeline card
// Personal-data kinds (audit privacy patterns: e-mail, phone, IP, IBAN, ID, card) found in a text. An
// answer that contains any is treated like an ungrounded one: regenerated once, then not shown.
std::vector<std::string> personalData(const std::string& text);

// One audit finding (a relationship pair is a finding of the relationships category): id, category,
// check, severity, title, columns, evidence, method, its named numbers, rows_used, rows_total, sampled,
// confidence, affected_share and the proposed action. No rows, no values, no SQL.
QJsonObject findingFacts(const analytics::audit::Finding& f);
Result<Explanation> explainFinding(IChatBackend& backend, const analytics::audit::Finding& f, const CancellationToken* token);

// The audit for "Summarise this dataset" and "What should I do next?": dataset, rows, columns, health_score,
// open counts, the top `top` open findings in rank order (id F1…, severity, title, columns, evidence,
// action) and the actions the app offers. Dismissed findings are left out.
QJsonObject auditFacts(const analytics::audit::Result& audit, const std::set<std::string>& dismissed, int top = 8);
Result<Explanation> summariseDataset(IChatBackend& backend, const QJsonObject& facts, const CancellationToken* token);
// v1.3 K4a (cloud extra): a data story for the report, from the same audit facts: 2-4 short paragraphs, every
// number cited and checked like any explanation. The user edits it before it is saved.
Result<Explanation> writeDataStory(IChatBackend& backend, const QJsonObject& facts, const CancellationToken* token);
// The findings are already ranked by the rules; the answer explains the first actions in that order.
Result<Explanation> whatNext(IChatBackend& backend, const QJsonObject& facts, const CancellationToken* token);

// The pipeline card (target, task, validation, metric, steps S1…, models) and, after a run, its result
// (chosen model, holdout score, mean and std per model). `step` >= 0 adds "step": "S<step+1>", the step
// to explain; otherwise the answer is "Why this model?".
QJsonObject pipelineFacts(const analytics::pipeline::Card& card, const QJsonObject& result, int step = -1);
Result<Explanation> explainPipeline(IChatBackend& backend, const QJsonObject& facts, const CancellationToken* token);
// v1.3 K4c (cloud extra): a review of the pipeline card for risks (leakage, a split that does not fit time or
// group data, imbalance, too little data); at most 5 lines, each citing the card; checked like any explanation.
Result<Explanation> reviewPipeline(IChatBackend& backend, const QJsonObject& facts, const CancellationToken* token);

// ---- Explain a chart (v1.1 A4): from the aggregate the chart draws (its CSV), never from rows
// The facts: chart (title), shows (the sampling badge), points, x and its first/last value, and per number
// column (at most 8) <col>_min, <col>_max, <col>_mean, <col>_first, <col>_last, <col>_at_max, <col>_at_min
// (the x value there); plus at most 24 evenly spaced rows (not cited). Numbers rounded to 4 significant digits.
QJsonObject chartFacts(const std::string& title, const std::string& shows, const std::string& csv);
// A3 rules as explainSuggestion: "Explain this chart" and "What should I check next?" (at most 3 checks).
Result<Explanation> explainChart(IChatBackend& backend, const QJsonObject& facts, const CancellationToken* token);
Result<Explanation> chartNextChecks(IChatBackend& backend, const QJsonObject& facts, const CancellationToken* token);

// ---- Help (AI week part 5): answer a question from the retrieved Help sections
// Facts: the question and the sections as H1, H2… (title, text). The answer has 1-5 sentences, each
// citing its section ([H1]), or exactly "I don't know." when the sections do not answer it.
QJsonObject helpFacts(const std::string& question, const std::vector<const help::Section*>& sections);
Result<Explanation> answerHelp(IChatBackend& backend, const std::string& question, const std::vector<const help::Section*>& sections,
                               const CancellationToken* token);
bool saysDontKnow(const std::string& answer);

// ---- Recommend next EDA steps and chart types
// The charts the app can open (ExplorePage): the answer may only name these.
const std::vector<std::string>& chartKinds();  // time_series, histogram, density, correlation, none

// Dataset profile for Recommend: dataset name, row and column counts, column roles, numeric
// columns (at most 60) and open findings (at most 12: kind, column, entity, rows_affected,
// rows_used, share_pct).
QJsonObject datasetFacts(const data::DatasetInfo& info, const data::rules::Roles& roles,
                         const std::vector<data::rules::Suggestion>& open);

struct Recommendation {
    std::string step;     // what to do
    std::string chart;    // one of chartKinds()
    std::vector<std::string> columns;  // columns of the dataset (the schema allows no others)
    std::string reason;   // why, with cited facts
    std::vector<Citation> cited;
};
struct Recommendations {
    std::vector<Recommendation> items;
    std::vector<std::string> dropped;  // why items were not shown (ungrounded, chart/column mismatch)
    int attempts = 0;
    double ms = 0;
};
// The answer is constrained by a JSON schema (chart kinds and column names are enums). Items with
// an ungrounded number or citation, or a chart that cannot show the named columns, are dropped;
// when nothing is left the request is repeated once.
Result<Recommendations> recommendNextSteps(IChatBackend& backend, const QJsonObject& facts, const CancellationToken* token);

// Validation helpers (exposed for tests).
std::string recommendSchema(const QJsonObject& facts);
// The columns as the chart uses them: duplicates removed, the time column dropped from a time series.
std::vector<std::string> chartColumns(const std::string& chart, std::vector<std::string> columns, const QJsonObject& facts);
// Empty = the chart can show these columns; otherwise why not.
std::string chartFits(const std::string& chart, const std::vector<std::string>& columns, const QJsonObject& facts);

// ---- Explain a dataset comparison (Data > Compare datasets…, next track N2)
// Facts: dataset_a, dataset_b, rows_a, rows_b, the number of columns per verdict (changed, drift,
// moderate, stable), columns (at most 8 that are not stable, most drift first: column, verdict, reason,
// psi, missing_a, missing_b, mean_a, mean_b, median_a, median_b, effect_name, effect, effect_size,
// new_categories, missing_categories) and, when measured, adversarial (auc, verdict, model, rows,
// separating: column, auc). Numbers to 4 significant digits. No rows.
QJsonObject driftFacts(const analytics::drift::DriftResult& r, const analytics::drift::Adversarial* adversarial,
                       const std::string& datasetA, const std::string& datasetB);
// Same A3 rules as explainSuggestion.
Result<Explanation> explainDrift(IChatBackend& backend, const QJsonObject& facts, const CancellationToken* token);

// ---- Explain clusters (Discover > Clusters, v1.2 U1)
// Facts: dataset, rows, clusters (the count), unassigned (rows without a cluster, when any) and, per
// cluster (at most 12, the largest first): cluster, size, share_pct and distinguishing (at most 3:
// column, mean, overall_mean, diff = standardised difference). Numbers to 4 significant digits. No rows.
QJsonObject clusterFacts(const analytics::ClusterProfile& p, const std::string& dataset);
// Same A3 rules as explainSuggestion.
Result<Explanation> explainClusters(IChatBackend& backend, const QJsonObject& facts, const CancellationToken* token);

// ---- Name a text group (Explore > Text groups, v1.2 U4c)
// The model reads the group's c-TF-IDF terms and at most 3 example texts (the group's most common texts:
// the only row text this task reads) and gives a short name (at most 5 words, 40 characters) and the
// terms it used. The answer follows a JSON schema whose terms are an enum of the group's terms; a name
// that is empty, too long, or with no term from the list is asked again once, then shown = false.
struct GroupName {
    bool shown = false;
    std::string name;
    std::vector<std::string> terms;  // the group's terms the name is based on (cited)
    int attempts = 0;
};
Result<GroupName> nameTextGroup(IChatBackend& backend, const std::vector<std::string>& terms, const std::vector<std::string>& examples,
                                const CancellationToken* token, const std::string& column = {});  // column: the texts' column (cloud checks)
// Exposed for tests: empty = a usable name; otherwise why not.
std::string groupNameProblem(const std::string& name, const std::vector<std::string>& cited, const std::vector<std::string>& terms);

// ---- Text health (Discover > Text health, v1.4 S2)
// Facts: dataset, column, rows, score and, per card with a problem (worst first, at most 10): card (id),
// title, rows (affected), share_pct, severity, detail. No row text. The plan names the order of the fixes
// and what a model needs, citing the cards; same A3 rules as explainSuggestion.
QJsonObject textHealthFacts(const data::transform::TextHealth& h, const std::string& dataset);
Result<Explanation> planFromTextHealth(IChatBackend& backend, const QJsonObject& facts, const CancellationToken* token);
// A pattern rule for one card: the model reads the card's title and detail and, at the row-text level
// only, at most 3 of its example texts, and answers {regex, meaning}. Usable: 1 to 300 characters, no
// backreferences or lookaround (DuckDB's RE2 has none), not one that matches everything; asked again once.
struct RegexRule {
    bool shown = false;
    std::string regex, meaning;
    int attempts = 0;
};
Result<RegexRule> suggestRegexRule(IChatBackend& backend, const data::transform::TextHealthCard& card, const CancellationToken* token,
                                   const std::string& column = {});
std::string regexRuleProblem(const std::string& regex);  // empty = usable

}  // namespace eda::assistant
