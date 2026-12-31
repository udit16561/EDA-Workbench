#include "assistant/Analyst.h"

#include <QJsonArray>
#include <QJsonDocument>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>

#include "assistant/Grounding.h"

namespace eda::assistant::analyst {

namespace insight = analytics::insight;

namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }
std::string ss(const QJsonValue& v) { return v.toString().toStdString(); }

double round4(double v) {
    if (!std::isfinite(v) || v == 0) return v;
    char b[40];
    std::snprintf(b, sizeof b, "%.4g", v);
    return std::strtod(b, nullptr);
}

const char* const kToolHelp =
    "Tools (argument names in brackets; columns are names from the card):\n"
    "- distribution [measure, group?]: how a numeric column is spread (median, quartiles, shape, outliers), optionally per group\n"
    "- ranking [group, measure?, agg? sum|avg|count, n?]: the top values of a group by a measure (Pareto share); a binary outcome as measure ranks by its rate\n"
    "- compare [group, measure | outcome, a?, b?, entity?]: two or more groups compared with a test and an effect size; a, b = two levels; entity = paired by it\n"
    "- relationship [x, y, controls?]: how two columns move together (correlation with interval, Spearman, slope; controls = partial correlation)\n"
    "- correlations [controls?]: all numeric columns against each other, adjusted for many tests\n"
    "- drivers [outcome]: which columns go with an outcome (ranked, adjusted for many tests, leakage flagged)\n"
    "- time_trend [time, measure?, grain? hour|day|week|month|quarter|year, agg?]: a measure over time (trend, unusual periods, level shift, weekday pattern)\n"
    "- lifecycle [outcome, column (a duration) | entity + time, group?]: time until an event (Kaplan-Meier), retention, repeats\n"
    "- what_changed [measure, time | column (a condition), a?, b?, group?]: two periods or two conditions, with the contribution of each group (waterfall) and the shift of the values\n"
    "- segments []: clusters and unusual rows (found by the Discover tools)\n"
    "- location [column | (latitude and longitude roles), measure?]: by place\n"
    "- text_terms [column (free text), group?]: the most frequent words\n";

std::string callJson(const insight::Call& c) {
    QJsonObject o{{"tool", qs(c.tool)}};
    const auto put = [&](const char* k, const std::string& v) {
        if (!v.empty()) o.insert(k, qs(v));
    };
    put("measure", c.measure), put("group", c.group), put("outcome", c.outcome), put("x", c.x), put("y", c.y), put("time", c.time), put("entity", c.entity), put("column", c.column),
        put("a", c.a), put("b", c.b), put("grain", c.grain), put("agg", c.agg);
    if (!c.controls.empty()) {
        QJsonArray a;
        for (const auto& k : c.controls) a.append(qs(k));
        o.insert("controls", a);
    }
    return QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString();
}

}  // namespace

std::string schemaCard(const insight::RoleCard& card) {
    std::string out = "Table: " + std::to_string(card.rows) + " rows" + (card.timeGrain.empty() ? "" : ", time grain " + card.timeGrain) + ".\nColumns (name: role, type):\n";
    for (const auto& c : card.columns) {
        if (c.role == insight::Role::Ignore) continue;
        out += "- " + c.name + ": " + insight::roleId(c.role) + ", " + c.type;
        if (!c.unit.empty() && c.unit != "share") out += ", unit " + c.unit;
        if (c.role == insight::Role::Outcome) out += std::string(", ") + insight::outcomeKindId(c.outcome) + (c.positive.empty() ? "" : " (event = '" + c.positive + "')");
        if (!c.parent.empty()) out += ", inside " + c.parent;
        if (!c.label.empty()) out += ", means " + c.label;
        out += "\n";
    }
    return out;
}

std::string planSchema() {
    QJsonArray tools;
    for (const auto& t : insight::toolIds()) tools.append(qs(t));
    const QJsonObject str{{"type", "string"}};
    QJsonObject callProps{{"tool", QJsonObject{{"type", "string"}, {"enum", tools}}}};
    for (const char* k : {"measure", "group", "outcome", "x", "y", "time", "entity", "column", "a", "b"}) callProps.insert(k, str);
    callProps.insert("grain", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"", "hour", "day", "week", "month", "quarter", "year"}}});
    callProps.insert("agg", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"", "sum", "avg", "count"}}});
    callProps.insert("controls", QJsonObject{{"type", "array"}, {"items", str}, {"maxItems", 6}});
    callProps.insert("n", QJsonObject{{"type", "integer"}, {"minimum", 3}, {"maximum", 25}});
    const QJsonObject call{{"type", "object"}, {"properties", callProps}, {"required", QJsonArray{"tool"}}, {"additionalProperties", false}};
    const QJsonObject schema{{"type", "object"},
                             {"properties", QJsonObject{{"calls", QJsonObject{{"type", "array"}, {"items", call}, {"maxItems", int(kMaxCalls)}}},
                                                        {"clarify", str},
                                                        {"choices", QJsonObject{{"type", "array"}, {"items", str}, {"maxItems", 4}}}}},
                             {"required", QJsonArray{"calls"}},
                             {"additionalProperties", false}};
    return QJsonDocument(schema).toJson(QJsonDocument::Compact).toStdString();
}

std::string planCharter() {
    return std::string(
               "You plan the analysis of one table for a question. You never see the data, only the card of its columns and their roles. "
               "Reply with JSON only: {\"calls\": [...], \"clarify\": \"\", \"choices\": []}. Use at most 6 calls, the fewest that answer the question. "
               "Use only column names that are on the card, exactly as written, and the tool's own argument names. "
               "A binary outcome can be the measure of ranking, compare and time_trend (its rate). "
               "If a word of the question could mean two or more columns and the card does not decide it, reply with no calls, one short question in clarify and the candidate column names in choices. "
               "For a follow-up, the earlier question and calls are given: keep their columns unless the new question changes them.\n") +
           kToolHelp;
}

insight::Plan parsePlan(const std::string& json, const insight::RoleCard& card, const data::DatasetInfo& ds) {
    insight::Plan p;
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(outerObject(json)), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        p.reason = "the model's plan was not JSON";
        return p;
    }
    const QJsonObject o = doc.object();
    std::vector<std::string> dropped;
    for (const auto& v : o.value("calls").toArray()) {
        const QJsonObject c = v.toObject();
        insight::Call call;
        call.tool = ss(c.value("tool"));
        call.measure = ss(c.value("measure")), call.group = ss(c.value("group")), call.outcome = ss(c.value("outcome"));
        call.x = ss(c.value("x")), call.y = ss(c.value("y")), call.time = ss(c.value("time")), call.entity = ss(c.value("entity"));
        call.column = ss(c.value("column")), call.a = ss(c.value("a")), call.b = ss(c.value("b")), call.grain = ss(c.value("grain")), call.agg = ss(c.value("agg"));
        for (const auto& k : c.value("controls").toArray()) call.controls.push_back(ss(k));
        if (c.contains("n")) call.n = std::clamp(c.value("n").toInt(10), 3, 25);
        if (Status st = insight::validate(call, card, ds); !st.isOk()) {
            dropped.push_back(call.tool + ": " + st.message());
            continue;
        }
        if (p.calls.size() < kMaxCalls && std::find(p.calls.begin(), p.calls.end(), call) == p.calls.end()) p.calls.push_back(call);
    }
    p.clarify = ss(o.value("clarify"));
    for (const auto& v : o.value("choices").toArray())
        if (card.find(ss(v))) p.choices.push_back(ss(v));
    if (!p.clarify.empty() && p.choices.size() < 2) p.clarify.clear();  // a question needs real choices
    if (!p.clarify.empty()) p.calls.clear();
    p.reason = "planned by the model";
    if (!dropped.empty()) {
        p.reason += "; left out: ";
        for (std::size_t i = 0; i < dropped.size(); ++i) p.reason += (i ? "; " : "") + dropped[i];
    }
    return p;
}

QJsonObject resultsJson(const std::vector<insight::Insight>& results) {
    QJsonObject out;
    for (const auto& r : results) {
        QJsonObject o{{"tool", qs(r.tool)}, {"title", qs(r.title)}, {"summary", qs(r.summary)}, {"rows_used", double(r.rowsUsed)}};
        QJsonArray cols, notes, top;
        for (const auto& c : r.columns) cols.append(qs(c));
        for (const auto& n : r.notes) notes.append(qs(n));
        QJsonObject nums;
        for (const auto& n : r.numbers) nums.insert(qs(n.key), round4(n.value));
        if (!r.values.empty() && r.chart != "matrix")
            for (std::size_t i = 0; i < r.categories.size() && i < 12; ++i) {
                QJsonObject t{{"label", qs(r.categories[i])}};
                for (std::size_t s = 0; s < r.values.size() && s < 4; ++s)
                    if (i < r.values[s].size() && std::isfinite(r.values[s][i])) t.insert(qs(s < r.series.size() ? r.series[s] : "value"), round4(r.values[s][i]));
                top.append(t);
            }
        o.insert("columns", cols);
        o.insert("numbers", nums);
        o.insert("notes", notes);
        if (!top.isEmpty()) o.insert("table", top);
        if (r.approx) o.insert("approximate", true);
        out.insert(qs(r.id), o);
    }
    return out;
}

std::string answerCharter(Style style) {
    std::string s =
        "You answer a question about a table from analysis results only (JSON: one object per result id). "
        "Every number you write must be copied from the results as written there (you may round it to a whole number or one decimal). "
        "After each sentence that uses a result, put its id in square brackets, like [r1]. Do not compute new numbers. "
        "Say that columns 'go with' each other, not that one causes the other, unless the result is a comparison of a treatment that was assigned at random (it never says so: then say it cannot tell). "
        "Mention a note when it changes the reading: Simpson's paradox, leakage, missing values, approximate numbers, a small group. "
        "Use the column names and the group labels as they appear. Write plain text, no headings, no tables.\n";
    s += style == Style::Simple ? "Style: simple. 2 to 4 short sentences for someone without statistics: no p-values or test names; say whether a difference is clear or could be chance."
                                : "Style: technical. 3 to 6 sentences: name the tests, the effect sizes with their size words, the intervals and p-values, and the adjustment for many tests when used.";
    return s;
}

std::vector<std::string> uncheckedNumbers(const std::string& text, const QJsonObject& results, const std::string& question) {
    GroundingSource src = groundingSource(results);
    const std::size_t n = src.numbers.size();
    for (std::size_t i = 0; i < n; ++i) src.numbers.push_back(-src.numbers[i]);
    for (const auto& t : numberTokens(question)) src.numbers.push_back(std::strtod(t.c_str(), nullptr));
    for (double c : {0.0, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0, 95.0, 100.0, 0.05, 0.001}) src.numbers.push_back(c);
    std::vector<std::string> bad;
    for (const auto& b : ungrounded(text, src))
        if (std::find(bad.begin(), bad.end(), b) == bad.end()) bad.push_back(b);
    return bad;
}

std::string modelFreeAnswer(const std::vector<insight::Insight>& results, Style style) {
    std::string out;
    for (const auto& r : results) {
        if (r.summary.empty()) continue;
        out += (out.empty() ? "" : "\n\n") + r.summary + " [" + r.id + "]";
        for (const auto& n : r.notes)
            if (style == Style::Technical || n.find("Simpson") != std::string::npos || n.find("leakage") != std::string::npos) out += " " + n;
    }
    return out.empty() ? "No result could be computed for this question." : out;
}

namespace {

Answer writeAnswer(IChatBackend* backend, const std::string& question, const std::vector<insight::Insight>& results, Style style, const CancellationToken* token) {
    Answer a;
    a.text = modelFreeAnswer(results, style);
    if (!backend || results.empty()) {
        a.note = backend ? "" : "AI is off: the answer is the results' own sentences.";
        return a;
    }
    if (backend->dataLevel() < kLevelExamples) {
        a.note = "The data-sharing level allows only the column names, so the results (with group names) stay on this PC: the answer is the results' own sentences.";
        return a;
    }
    const QJsonObject res = resultsJson(results);
    ChatRequest rq;
    rq.feature = "analyst";
    rq.dataLevel = kLevelExamples;  // aggregates and group labels
    rq.system = answerCharter(style);
    rq.user = "Question: " + question + "\nResults:\n" + QJsonDocument(res).toJson(QJsonDocument::Compact).toStdString();
    rq.maxTokens = style == Style::Simple ? 350 : 600;
    auto reply = backend->chat(rq, token);
    if (!reply) {
        a.note = "The model did not answer (" + reply.status().message() + "): the answer is the results' own sentences.";
        return a;
    }
    a.provider = reply->provider, a.model = reply->model, a.costUsd += reply->costUsd;
    std::string text = stripThinking(reply->text);
    auto bad = uncheckedNumbers(text, res, question);
    if (!bad.empty()) {  // one re-ask with the numbers that are not in the results
        a.reasked = true;
        std::string list;
        for (std::size_t i = 0; i < bad.size(); ++i) list += (i ? ", " : "") + bad[i];
        rq.history.push_back({"assistant", text, {}, {}});
        rq.user += "\n\nYour answer was:\n" + text + "\n\nThese numbers or citations are not in the results: " + list +
                   ". Write the answer again, copying numbers only from the results and citing their ids.";
        auto again = backend->chat(rq, token);
        if (again) {
            a.costUsd += again->costUsd;
            text = stripThinking(again->text);
            bad = uncheckedNumbers(text, res, question);
        }
    }
    if (!bad.empty() || text.empty()) {
        a.note = "The model's answer had numbers that are not in the results; the results' own sentences are shown.";
        return a;
    }
    if (citations(text).empty()) {
        a.note = "The model's answer cited no result; the results' own sentences are shown.";
        return a;
    }
    a.text = text;
    a.fromModel = true;
    return a;
}

}  // namespace

Result<Run> ask(IChatBackend* backend, data::Connection& conn, const data::DatasetInfo& ds, const insight::RoleCard& card, const std::string& question, const AskOptions& options,
                const CancellationToken* token) {
    Run run;
    run.question = question;
    data::ExecuteOptions exec;
    exec.token = token;
    exec.stage = "Analyst";
    const std::string ruleQuestion = options.previousQuestion.empty() ? question : options.previousQuestion + " " + question;
    const insight::Plan rules = insight::rulePlan(ruleQuestion, card);
    const bool rulesSure = !rules.calls.empty() && rules.reason.rfind("no clear kind", 0) != 0;
    // A vague word that fits several columns is asked about before any model call (v1.5 L2, tuned on dev).
    if (backend && !rules.clarify.empty()) {
        run.plan = rules;
        run.planBy = "rules";
        return run;
    }
    if (backend) {
        ChatRequest rq;
        rq.feature = "analyst";
        rq.dataLevel = kLevelAggregates;  // column names and roles only
        rq.system = planCharter() + "\n" + schemaCard(card);
        rq.user = "Question: " + question;
        if (!options.previousQuestion.empty()) {
            rq.user = "Earlier question: " + options.previousQuestion + "\nEarlier calls:";
            for (const auto& c : options.previousCalls) rq.user += "\n" + callJson(c);
            rq.user += "\nFollow-up question: " + question;
        }
        rq.jsonSchema = planSchema();
        rq.maxTokens = 500;
        auto reply = backend->chat(rq, token);
        if (token && token->isCancelled()) return Status(ErrorCode::Cancelled, "cancelled");
        if (reply) {
            run.costUsd += reply->costUsd;
            run.plan = parsePlan(stripThinking(reply->text), card, ds);
            run.planBy = "model";
        } else {
            run.plan.reason = "the model did not answer (" + reply.status().message() + ")";
        }
    }
    // A model plan that names none of the columns the question names, while the rules have a plan of their own
    // for the kind of question, is off target: the rules plan instead (v1.5 L2, tuned on the dev split).
    if (run.planBy == "model" && !run.plan.calls.empty()) {
        std::vector<std::string> named;
        for (const auto& [col, score] : insight::matchColumns(options.previousQuestion + " " + question, card))
            if (score >= 0.9) named.push_back(col);
        bool uses = named.empty();
        for (const auto& c : run.plan.calls)
            for (const std::string* f : {&c.measure, &c.group, &c.outcome, &c.x, &c.y, &c.time, &c.entity, &c.column})
                uses |= std::find(named.begin(), named.end(), *f) != named.end();
        if (!uses && rulesSure) {
            run.plan = rules;
            run.planBy = "rules";
            run.plan.reason += " (the model's plan used none of the columns the question names: the rules planned instead)";
        } else if (rulesSure && std::find(run.plan.calls.begin(), run.plan.calls.end(), rules.calls.front()) == run.plan.calls.end() &&
                   std::none_of(run.plan.calls.begin(), run.plan.calls.end(), [&](const insight::Call& c) { return c.tool == rules.calls.front().tool; })) {
            // the kind of question the rules recognise (a ranking, a lifecycle...) is always answered: its call goes first
            run.plan.calls.insert(run.plan.calls.begin(), rules.calls.front());
            if (run.plan.calls.size() > kMaxCalls) run.plan.calls.resize(kMaxCalls);
            run.plan.reason += (run.plan.reason.empty() ? "" : "; ") + std::string("with the ") + insight::toolTitle(rules.calls.front().tool) + " the question asks for";
        }
    }
    if (run.plan.calls.empty() && run.plan.clarify.empty()) {
        const std::string why = run.plan.reason;
        run.plan = rules;
        run.planBy = "rules";
        if (backend && !why.empty()) run.plan.reason += " (" + why + ": the rules planned instead)";
    }
    if (!run.plan.clarify.empty()) return run;
    int next = options.firstResult;
    for (const auto& call : run.plan.calls) {
        if (token && token->isCancelled()) return Status(ErrorCode::Cancelled, "cancelled");
        auto r = insight::run(conn, ds, card, call, options.resultPrefix + std::to_string(next), exec);
        if (!r) {
            if (r.status().code() == ErrorCode::Cancelled) return r.status();
            run.failed.push_back(insight::toolTitle(call.tool) + ": " + r.status().message());
            continue;
        }
        ++next;
        run.results.push_back(std::move(*r));
    }
    run.answer = writeAnswer(backend, question, run.results, options.style, token);
    run.costUsd += run.answer.costUsd;
    return run;
}

Result<Run> autoInsights(data::Connection& conn, const data::DatasetInfo& ds, const insight::RoleCard& card, const AskOptions& options,
                         const CancellationToken* token) {
    Run run;
    run.question = "Auto insights";
    run.planBy = "auto";
    run.plan.calls = insight::autoInsights(card, kMaxCalls);
    run.plan.reason = "the main facts of the confirmed roles, without a model";
    data::ExecuteOptions exec;
    exec.token = token;
    exec.stage = "Analyst";
    int next = options.firstResult;
    for (const auto& call : run.plan.calls) {
        if (token && token->isCancelled()) return Status(ErrorCode::Cancelled, "cancelled");
        auto r = insight::run(conn, ds, card, call, options.resultPrefix + std::to_string(next), exec);
        if (!r) {
            if (r.status().code() == ErrorCode::Cancelled) return r.status();
            run.failed.push_back(insight::toolTitle(call.tool) + ": " + r.status().message());
            continue;
        }
        ++next;
        run.results.push_back(std::move(*r));
    }
    run.answer.text = modelFreeAnswer(run.results, options.style);
    run.answer.note = "Auto insights are written from the results without a model.";
    return run;
}

QJsonObject reportEntry(const Run& run, const std::string& dataset) {
    QJsonArray results;
    for (const auto& r : run.results) {
        QJsonArray notes;
        for (const auto& n : r.notes) notes.append(QString::fromStdString(n));
        results.append(QJsonObject{{"id", QString::fromStdString(r.id)}, {"title", QString::fromStdString(r.title)},
                                   {"summary", QString::fromStdString(r.summary)}, {"notes", notes}});
    }
    const std::string by = run.answer.fromModel ? run.answer.provider + (run.answer.model.empty() ? "" : ", " + run.answer.model) : "the built-in rules (no model)";
    return QJsonObject{{"dataset", QString::fromStdString(dataset)}, {"question", QString::fromStdString(run.question)},
                       {"answer", QString::fromStdString(run.answer.text)}, {"by", QString::fromStdString(by)}, {"results", results}};
}

Answer explain(IChatBackend* backend, const Run& run, Style style, const CancellationToken* token) { return writeAnswer(backend, run.question, run.results, style, token); }

}  // namespace eda::assistant::analyst
