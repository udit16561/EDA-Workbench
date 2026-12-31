#pragma once
// v1.5 L2: the analyst. A question goes to a plan of at most 6 typed tool calls (analytics/Insight.h), written
// by the model from a card of column names and roles (no values: data level 1) and validated against the data,
// or by the rule planner when the AI is off or the model's plan does not fit. The engine runs the calls; the
// model writes the answer from the results only (level 2: aggregates and group names), citing the result ids,
// and every number in it is checked against the results. A number that is not there gets one re-ask with the
// list; still wrong, the model-free answer (the results' own sentences) is shown instead. The same charter
// and schemas for every provider and tier. Qt Core JSON only; run inside a job.

#include <QJsonObject>

#include <string>
#include <vector>

#include "analytics/Insight.h"
#include "assistant/ChatBackend.h"

namespace eda::assistant::analyst {

inline constexpr std::size_t kMaxCalls = 6;

enum class Style { Simple, Technical };

// The card the planner sees: one line per column (name, role, type, unit, outcome value, parent); no values.
std::string schemaCard(const analytics::insight::RoleCard& card);
// The JSON schema of a plan: {"calls": [ {tool, measure, group, ...} ], "clarify": "", "choices": []}.
std::string planSchema();
std::string planCharter();
// The model's plan, parsed and checked: unknown tools and columns are dropped (with the reason in `reason`),
// at most kMaxCalls. Empty calls and no clarify = nothing usable (the caller falls back to the rules).
analytics::insight::Plan parsePlan(const std::string& json, const analytics::insight::RoleCard& card, const data::DatasetInfo& ds);

// The results as the answer's source: {"r1": {tool, title, columns, summary, numbers{}, notes[], top[]}, ...};
// numbers are rounded to 4 significant digits (what the model may copy).
QJsonObject resultsJson(const std::vector<analytics::insight::Insight>& results);
std::string answerCharter(Style style);
// Numbers of `text` not found in the results (also as absolute values), the question, or 0..10, 95, 100,
// 0.05, 0.001; and citations that name no result. Empty = every number is checked.
std::vector<std::string> uncheckedNumbers(const std::string& text, const QJsonObject& results, const std::string& question);
// The answer without a model: the results' summaries with their ids; Technical adds the notes.
std::string modelFreeAnswer(const std::vector<analytics::insight::Insight>& results, Style style);

struct Answer {
    std::string text;
    bool fromModel = false;
    bool reasked = false;                 // the first answer had unchecked numbers
    std::vector<std::string> unchecked;  // of the shown text: empty for a model answer that passed and for the model-free one
    std::string provider, model;
    double costUsd = 0;
    std::string note;  // why the model-free answer is shown ("" = the model's)
};

struct Run {
    std::string question;
    analytics::insight::Plan plan;
    std::string planBy;  // "model" or "rules"
    std::vector<analytics::insight::Insight> results;
    std::vector<std::string> failed;  // "tool: reason" of calls that did not run
    Answer answer;
    double costUsd = 0;  // plan + answer
};

struct AskOptions {
    Style style = Style::Simple;
    std::string previousQuestion;                         // a follow-up: the question before
    std::vector<analytics::insight::Call> previousCalls;  // and its calls
    std::string resultPrefix = "r";                       // result ids r1, r2... (follow-ups continue the numbering)
    int firstResult = 1;
};

// backend == nullptr: AI off (rules plan, model-free answer). A clarify plan returns with no results.
Result<Run> ask(IChatBackend* backend, data::Connection& conn, const data::DatasetInfo& ds, const analytics::insight::RoleCard& card, const std::string& question,
                const AskOptions& options, const CancellationToken* token);
// Auto insights without a model: the calls of insight::autoInsights from the confirmed roles, run, and the
// model-free answer (planBy "auto").
Result<Run> autoInsights(data::Connection& conn, const data::DatasetInfo& ds, const analytics::insight::RoleCard& card, const AskOptions& options,
                         const CancellationToken* token);
// What "Add to report" saves (answers.json): question, answer, who answered, and per result its id, title,
// summary and notes. No rows.
QJsonObject reportEntry(const Run& run, const std::string& dataset);
// Rewrites the answer of a finished run in the other style (Explain simply / technically); no new tool calls.
Answer explain(IChatBackend* backend, const Run& run, Style style, const CancellationToken* token);

}  // namespace eda::assistant::analyst
