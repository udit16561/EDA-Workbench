#include "project/Report.h"

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QString>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "analytics/StatEngine.h"
#include "project/JsonIo.h"
#include "project/ModelResults.h"

namespace eda::project {
namespace {

std::string esc(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out += c;
        }
    }
    return out;
}
std::string esc(const QString& s) { return esc(s.toStdString()); }

std::string count(std::int64_t n) {
    if (n < 0) return "—";
    std::string d = std::to_string(n), out;
    for (std::size_t i = 0; i < d.size(); ++i) {
        if (i && (d.size() - i) % 3 == 0) out += ',';
        out += d[i];
    }
    return out;
}

std::string num(const QJsonValue& v) {
    if (!v.isDouble() || !std::isfinite(v.toDouble())) return "—";
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.4g", v.toDouble());
    return buf;
}

}  // namespace

std::string pValueCell(const QJsonValue& v) {
    if (!v.isDouble() || !std::isfinite(v.toDouble())) return "—";
    const double p = v.toDouble();
    char shown[32];
    std::snprintf(shown, sizeof shown, "%.3f", p);
    const std::string full = QString::number(p, 'g', QLocale::FloatingPointShortest).toStdString();
    return "<span title=\"p = " + full + "\">" + (p < 0.001 ? std::string("&lt; 0.001") : std::string(shown)) + "</span>";
}

namespace {

std::string base64(const std::string& bytes) {
    return QByteArray(bytes.data(), qsizetype(bytes.size())).toBase64().toStdString();
}

std::string compact(const QJsonObject& o) {
    std::string s = QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString();
    if (s.size() > 240) {
        std::size_t n = 237;
        while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;  // not inside a UTF-8 character
        s = s.substr(0, n) + "...";
    }
    return s;
}

std::string join(const std::vector<std::string>& v) {
    std::string out;
    for (const auto& s : v) out += (out.empty() ? "" : ", ") + s;
    return out;
}

void th(std::string& h, std::initializer_list<const char*> cols) {
    h += "<tr>";
    for (const char* c : cols) h += std::string("<th>") + c + "</th>";
    h += "</tr>\n";
}
// A severity word with visual weight (design review F11): critical/error red, warning amber, others plain.
std::string severityBadge(const std::string& severity) {
    const std::string cls = severity == "critical" || severity == "error" ? "sev sev-bad" : severity == "warning" ? "sev sev-warn" : "sev";
    return "<span class=\"" + cls + "\">" + esc(severity) + "</span>";
}

// "2026-12-02T20:55:58Z" -> "2026-12-02 20:55 UTC" (design review F7); anything else unchanged.
std::string readableUtc(const std::string& iso) {
    if (iso.size() >= 17 && iso[10] == 'T' && iso.back() == 'Z') return iso.substr(0, 10) + " " + iso.substr(11, 5) + " UTC";
    return iso;
}

void td(std::string& h, std::initializer_list<std::string> cells) {
    h += "<tr>";
    for (const auto& c : cells) h += "<td>" + c + "</td>";
    h += "</tr>\n";
}

// v1.5 L2: each added answer: the question, the cited text, who wrote it, and the results it cites (summary, notes).
void answers(std::string& h, const QJsonArray& list) {
    if (list.isEmpty()) return;
    h += "<h2>Answers</h2>\n";
    for (const auto& v : list) {
        const QJsonObject a = v.toObject();
        h += "<h3>" + esc(a.value("question").toString()) + "</h3>\n";
        h += "<p>" + esc(a.value("answer").toString()) + "</p>\n";
        h += "<p><i>Dataset " + esc(a.value("dataset").toString()) + "; written by " + esc(a.value("by").toString()) +
             "; every number is checked against the results below.</i></p>\n";
        const QJsonArray results = a.value("results").toArray();
        if (results.isEmpty()) continue;
        h += "<table>\n";
        th(h, {"Result", "What it found", "Notes"});
        for (const auto& r : results) {
            const QJsonObject o = r.toObject();
            std::string notes;
            for (const auto& n : o.value("notes").toArray()) notes += (notes.empty() ? "" : "<br>") + esc(n.toString());
            td(h, {esc(o.value("id").toString()) + " " + esc(o.value("title").toString()), esc(o.value("summary").toString()), notes});
        }
        h += "</table>\n";
    }
}

void statistics(std::string& h, const QJsonArray& results) {
    h += "<h2>Statistics results</h2>\n";
    if (results.isEmpty()) { h += "<p>No saved statistics results.</p>\n"; return; }
    for (const auto& v : results) {
        const QJsonObject o = v.toObject();
        h += "<h3>" + esc(o.value("title").toString()) + "</h3>\n";
        h += "<p>" + esc(o.value("columns").toString()) + " · dataset " + esc(o.value("dataset").toString()) +
             " · n = " + count(std::int64_t(o.value("n").toDouble(-1))) + "</p>\n";
        if (const QString data = o.value("data").toString(); !data.isEmpty())  // as the app says it (design review F8)
            h += "<p>Computed on " + (data == "rows" ? std::string("all rows") : esc(data)) + ".</p>\n";
        h += "<table>\n";
        th(h, {"Statistic", "df", "p", "95% CI", "Effect size"});
        // degrees of freedom as the app shows them: 16,914, not 1.691e+04
        const auto dfText = [](const QJsonValue& v) {
            return v.isDouble() && std::isfinite(v.toDouble()) && std::abs(v.toDouble()) >= 1000 ? count(std::llround(v.toDouble())) : num(v);
        };
        std::string df = dfText(o.value("df"));
        if (o.value("df2").isDouble()) df += ", " + dfText(o.value("df2"));
        std::string ci = o.value("ci_low").isDouble()
                             ? esc(o.value("ci_of").toString()) + " [" + num(o.value("ci_low")) + ", " + num(o.value("ci_high")) + "]"
                             : "—";
        std::string effect = o.value("effect").isDouble() ? esc(o.value("effect_name").toString()) + " = " + analytics::stats::formatEffect(o.value("effect").toDouble()) +
                                                                " (" + esc(o.value("effect_size").toString()) + ")"
                                                          : "—";
        td(h, {esc(o.value("statistic_name").toString()) + " = " + num(o.value("statistic")), df, pValueCell(o.value("p")), ci, effect});
        h += "</table>\n";
        h += "<p>" + esc(o.value("sentence").toString()) + "</p>\n";
        const QJsonArray checks = o.value("checks").toArray();
        if (!checks.isEmpty()) {
            h += "<ul>\n";
            for (const auto& c : checks) {
                const QJsonObject k = c.toObject();
                h += std::string("<li>") + (k.value("ok").toBool() ? "OK" : "<b>Warning</b>") + ": " +
                     esc(k.value("label").toString()) + " — " + esc(k.value("detail").toString()) + "</li>\n";
            }
            h += "</ul>\n";
        }
        const QJsonArray pairs = o.value("pairs").toArray();
        if (!pairs.isEmpty()) {
            h += "<table>\n";
            th(h, {"Pair", "Difference", "p (adjusted)", "95% CI"});
            for (const auto& p : pairs) {
                const QJsonObject k = p.toObject();
                td(h, {esc(k.value("a").toString()) + " – " + esc(k.value("b").toString()), num(k.value("diff")), pValueCell(k.value("p")),
                       "[" + num(k.value("ci_low")) + ", " + num(k.value("ci_high")) + "]"});
            }
            h += "</table>\n";
        }
    }
}

// Small bar line of shares, e.g. "▁▃▇▅▂" (both lines of a column share one scale).
std::string bars(const QJsonArray& hist, const char* key, double top) {
    static const char* const kBars[] = {"▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};
    std::string out;
    for (const auto& v : hist) {
        const double x = v.toObject().value(QLatin1String(key)).toDouble();
        out += top > 0 && x > 0 ? kBars[std::min(7, int(x / top * 7.999))] : " ";
    }
    return out;
}

void comparisons(std::string& h, const QJsonArray& results) {
    if (results.isEmpty()) return;
    h += "<h2>Dataset comparisons</h2>\n";
    for (const auto& v : results) {
        const QJsonObject o = v.toObject();
        h += "<h3>" + esc(o.value("dataset_a").toString()) + " → " + esc(o.value("dataset_b").toString()) + "</h3>\n";
        h += "<p>" + count(std::int64_t(o.value("rows_a").toDouble(-1))) + " → " + count(std::int64_t(o.value("rows_b").toDouble(-1))) +
             " rows · " + esc(o.value("time").toString()) + "</p>\n";
        for (const auto& w : o.value("warnings").toArray()) h += "<p><i>" + esc(w.toString()) + "</i></p>\n";
        // Next track N2: adversarial validation and the AI explanation, when they were made before saving.
        const QJsonObject adv = o.value("adversarial").toObject();
        if (adv.value("auc").isDouble()) {
            std::string sep;
            for (const auto& x : adv.value("separating").toArray())
                sep += (sep.empty() ? "" : ", ") + esc(x.toObject().value("column").toString()) + " (" + num(x.toObject().value("auc")) + ")";
            h += "<p>Can a model tell the two apart? <b>" + esc(adv.value("verdict").toString()) + "</b>: AUC " + num(adv.value("auc")) +
                 " (0.5 = not at all), " + count(std::int64_t(adv.value("rows").toDouble())) + " rows" +
                 (sep.empty() ? std::string() : "; columns that separate them most: " + sep) + ".</p>\n";
        }
        if (!o.value("explanation").toString().isEmpty())
            h += "<p><i>Assistant (checked against the comparison):</i> " + esc(o.value("explanation").toString()) + "</p>\n";
        const QJsonArray cols = o.value("columns").toArray();
        h += "<table>\n";
        th(h, {"Column", "Verdict", "Change", "Missing", "Test", "p", "PSI", "Mean / median", "Effect size", "Distribution (before / after)"});
        constexpr qsizetype kMaxRows = 50;  // most drift first; the CSV export has every column
        for (qsizetype i = 0; i < cols.size() && i < kMaxRows; ++i) {
            const QJsonObject c = cols[i].toObject();
            auto pct = [&](const char* k) {
                const QJsonValue x = c.value(QLatin1String(k));
                return x.isDouble() ? num(QJsonValue(x.toDouble() * 100)) + "%" : std::string("—");
            };
            auto opt = [&](const char* k) { return c.value(QLatin1String(k)).isDouble() ? num(c.value(QLatin1String(k))) : std::string("—"); };
            const std::string test = c.value("test").toString().isEmpty()
                                         ? esc(c.value("note").toString())
                                         : esc(c.value("statistic_name").toString()) + " = " + num(c.value("statistic"));
            const std::string psi = c.value("psi").isDouble() ? num(c.value("psi")) + " (" + esc(c.value("psi_level").toString()) + ")" : "—";
            const std::string shift = c.value("mean_a").isDouble()
                                          ? opt("mean_a") + " → " + opt("mean_b") + " / " + opt("median_a") + " → " + opt("median_b")
                                          : "—";
            const std::string effect = c.value("effect").isDouble() ? esc(c.value("effect_name").toString()) + " = " + analytics::stats::formatEffect(c.value("effect").toDouble()) +
                                                                          " (" + esc(c.value("effect_size").toString()) + ")"
                                                                    : "—";
            const QJsonArray hist = c.value("histogram").toArray();
            double top = 0;
            for (const auto& b : hist) top = std::max({top, b.toObject().value("a").toDouble(), b.toObject().value("b").toDouble()});
            const std::string verdict = c.value("verdict").toString().isEmpty()
                                            ? std::string("—")
                                            : "<b>" + esc(c.value("verdict").toString()) + "</b><br>" + esc(c.value("reason").toString());
            td(h, {esc(c.value("column").toString()), verdict, esc(c.value("change").toString()), pct("missing_a") + " → " + pct("missing_b"), test,
                   pValueCell(c.value("p")), psi, shift, effect, "<span class=\"mono\">" + bars(hist, "a", top) + "<br>" + bars(hist, "b", top) + "</span>"});
        }
        h += "</table>\n";
        if (cols.size() > kMaxRows) h += "<p>" + std::to_string(cols.size() - kMaxRows) + " more columns with less drift are not shown.</p>\n";
    }
}

void modelResults(std::string& h, const ReportInput& in) {
    if (in.modelResults.isEmpty()) return;
    h += "<h2>Model comparisons</h2>\n<p>No trained model is saved.</p>\n";
    for (const auto& v : in.modelResults) {
        const QJsonObject o = v.toObject(), c = o.value("confirmed").toObject();
        auto text = [](const QJsonObject& from, const char* k) { return esc(from.value(QLatin1String(k)).toString()); };
        h += "<h3>" + text(c, "target") + " · dataset " + text(o, "dataset") + "</h3>\n";
        switch (versionState(in.recipe, o.value("dataset_output").toString().toStdString(), in.datasetOutput)) {
            case VersionState::Same: break;
            case VersionState::Outdated:
                h += "<p><b>Outdated:</b> computed on another version of this data than the one in this report.</p>\n";
                break;
            case VersionState::OtherDataset: h += "<p><i>Computed on another dataset than the one summarised above.</i></p>\n"; break;
            case VersionState::Unknown: h += "<p><i>The dataset version of this result cannot be compared with this report.</i></p>\n"; break;
        }
        h += "<p>" + text(o, "time") + " · EDA Workbench " + text(o, "app_version") + " · " + count(std::int64_t(o.value("rows").toDouble(-1))) +
             " rows compared</p>\n";
        h += "<table>\n";
        th(h, {"Confirmed", "Answer"});
        td(h, {"Target", text(c, "target")});
        td(h, {"Task", text(c, "task")});
        td(h, {"Time", c.value("time").toString().isEmpty() ? std::string("does not matter") : text(c, "time")});
        td(h, {"Groups", c.value("groups").toString().isEmpty() ? std::string("do not matter") : text(c, "groups")});
        td(h, {"Test", text(c, "validation") + ", " + num(c.value("folds")) + " folds"});
        h += "</table>\n";
        std::vector<std::string> inputs;
        for (const auto& i : o.value("inputs").toArray()) inputs.push_back(esc(i.toString()));
        h += "<p>Inputs: " + join(inputs) + "</p>\n";
        h += "<p>Metric: " + text(o, "metric") + (o.value("higher_is_better").toBool() ? " (higher is better)" : " (lower is better)") +
             ". Fold columns give training rows / test rows.</p>\n";
        h += "<table>\n<tr><th>Model</th><th>Mean</th><th>±</th><th>In training rows</th>";
        for (const auto& f : o.value("folds").toArray()) {
            const QJsonObject k = f.toObject();
            h += "<th>Fold " + num(k.value("fold")) + " (" + count(std::int64_t(k.value("train_rows").toDouble())) + " / " +
                 count(std::int64_t(k.value("test_rows").toDouble())) + ")</th>";
        }
        h += "</tr>\n";
        for (const auto& m : o.value("models").toArray()) {
            const QJsonObject k = m.toObject();
            auto values = [&](const char* key) {
                std::vector<double> out;
                for (const auto& x : k.value(QLatin1String(key)).toArray()) out.push_back(x.toDouble());
                return out;
            };
            const auto test = values("test");
            h += "<tr><td>" + text(k, "title") + "</td><td>" + num(analytics::mean(test)) + "</td><td>" + num(analytics::standardDeviation(test)) +
                 "</td><td>" + num(analytics::mean(values("train"))) + "</td>";
            for (double x : test) h += "<td>" + num(x) + "</td>";
            h += "</tr>\n";
        }
        h += "</table>\n";
        for (const auto& s : o.value("skipped").toArray()) h += "<p><i>" + esc(s.toString()) + "</i></p>\n";
        h += "<p>" + text(o.value("suggested").toObject(), "text") + "</p>\n";
        for (const char* when : {"before", "measured"}) {
            h += std::string("<p>Leakage audit, ") + (QLatin1String(when) == QLatin1String("before") ? "before the comparison" : "measured") +
                 ":</p>\n<ul>\n";
            for (const auto& a : o.value("audit").toArray()) {
                const QJsonObject k = a.toObject();
                if (k.value("when").toString() != QLatin1String(when)) continue;
                const QString level = k.value("level").toString();
                h += std::string("<li>") + (level == "warning" ? "<b>Warning</b>" : level == "note" ? "Note" : "OK") + ": " + text(k, "title") +
                     " — " + text(k, "detail") + "</li>\n";
            }
            h += "</ul>\n";
        }
    }
}

}  // namespace

// AI week part 3: the newest pipeline runs (card + worker result), only when some are saved.
void pipelines(std::string& h, const QJsonArray& all) {
    if (all.isEmpty()) return;
    h += "<h2>Pipelines</h2>\n<p>No trained model is saved. Scores: mean of the cross-validation folds on the model rows, and once on rows held out before any fitting.</p>\n";
    for (qsizetype i = all.size(); i-- > 0 && i >= all.size() - 3;) {
        const QJsonObject e = all[i].toObject(), card = e["card"].toObject(), r = e["result"].toObject(), v = card["validation"].toObject();
        const std::string metric = r["metric"].toString().toStdString();
        h += "<h3>" + esc(card["target"].toString()) + " (" + esc(card["task"].toString()) + ") · dataset " + esc(e["dataset"].toString()) + " · " +
             esc(e["time_utc"].toString()) + "</h3>\n";
        h += "<p>Validation: " + esc(v["splitter"].toString()) + ", " + std::to_string(v["folds"].toInt()) + " folds; holdout: " + esc(v["holdout"].toString()) +
             ". Chosen: <b>" + esc(r["chosen"].toString()) + "</b>, " + esc(QString::fromStdString(metric)) + " on the holdout " +
             num(r["holdout"].toObject()[QString::fromStdString(metric)]) + ".</p>\n";
        h += "<table>\n";
        th(h, {"Model", "Mean of the folds", "Folds"});
        for (const QJsonValue mv : r["models"].toArray()) {
            const QJsonObject m = mv.toObject();
            td(h, {esc(m["model"].toString()), num(m["mean"]), std::to_string(m["test"].toArray().size())});
        }
        h += "</table>\n";
        QStringList dropped;
        for (const QJsonValue d : card["dropped"].toArray()) dropped << d.toString();
        if (!dropped.isEmpty()) h += "<p>Left out: " + esc(dropped.join(", ")) + ".</p>\n";
        QStringList top;
        for (const QJsonValue iv : r["importances"].toArray()) {
            if (top.size() == 5) break;
            top << iv.toObject()["input"].toString();
        }
        if (!top.isEmpty()) h += "<p>Most important inputs on the holdout (permutation): " + esc(top.join(", ")) + ".</p>\n";
    }
}

std::string renderReportHtml(const ReportInput& in) {
    const std::string title = esc(in.project.name.empty() ? std::string("Untitled project") : in.project.name);
    std::string h;
    h += "<!DOCTYPE html>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">"
         // a second line of defence behind esc(): no scripts, nothing from outside this file
         "<meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'none'; img-src data:; style-src 'unsafe-inline'\">\n";
    h += "<title>" + title + " — report</title>\n";
    h += "<style>body{font-family:'Segoe UI',sans-serif;font-size:10pt;color:#1f2328;margin:24px}"
         "h1{font-size:18pt}h2{font-size:13pt;border-bottom:1px solid #d0d7de;margin-top:24px}h3{font-size:11pt}"
         "table{border-collapse:collapse;margin:6px 0}th,td{border:1px solid #d0d7de;padding:3px 8px;text-align:left}"
         "th{background:#f6f8fa}.mono{font-family:Consolas,monospace;font-size:9pt}"
         ".sev{display:inline-block;padding:0 6px;border-radius:8px;font-size:9pt;background:#eaeef2;color:#1f2328}"
         ".sev-bad{background:#ffebe9;color:#a40e26;font-weight:600}.sev-warn{background:#fff8c5;color:#7d4e00;font-weight:600}</style>\n</head>\n<body>\n";
    h += "<h1>" + title + "</h1>\n";
    h += "<p>Generated " + esc(readableUtc(in.generatedUtc)) + " by EDA Workbench " + esc(in.appVersion) + "</p>\n";

    // 1. dataset summary
    h += "<h2>Dataset summary</h2>\n";
    if (in.datasetName.empty()) {
        h += "<p>No dataset open.</p>\n";
    } else {
        h += "<p><b>" + esc(in.datasetName) + "</b>: " + count(in.datasetRows) + " rows, " +
             std::to_string(in.columns.size()) + " columns</p>\n";
        if (!in.columns.empty()) {
            h += "<table>\n";
            th(h, {"Column", "Type", "Missing"});
            for (const auto& c : in.columns) td(h, {esc(c.name), esc(c.type), count(c.missing)});
            h += "</table>\n";
        }
    }

    // 2. recipe
    if (!in.story.empty()) {  // v1.3 K4a: the user's edited text, paragraph by paragraph
        h += "<h2>Data story</h2>\n";
        std::size_t from = 0;
        while (from < in.story.size()) {
            std::size_t to = in.story.find("\n\n", from);
            if (to == std::string::npos) to = in.story.size();
            const std::string para = in.story.substr(from, to - from);
            if (para.find_first_not_of(" \t\r\n") != std::string::npos) h += "<p>" + esc(para) + "</p>\n";
            from = to + 2;
        }
        h += "<p><i>Drafted by " + esc(in.storyBy.empty() ? std::string("a cloud model") : in.storyBy) +
             " from the data audit's numbers (each one checked), then edited in EDA Workbench. Check it before you share it.</i></p>\n";
    }
    h += "<h2>Recipe</h2>\n";
    if (in.recipe.steps.empty()) {
        h += "<p>The recipe has no steps.</p>\n";
    } else {
        h += "<table>\n";
        th(h, {"#", "Step", "Operation", "Inputs", "Rows", "Enabled"});
        int i = 0;
        for (const auto& s : in.recipe.steps) {
            auto it = in.rowsByOutput.find(s.output);
            td(h, {std::to_string(++i), esc(s.id), esc(s.op), esc(join(s.inputs)),
                   count(it == in.rowsByOutput.end() ? -1 : it->second), s.enabled ? "yes" : "no"});
        }
        h += "</table>\n";
    }

    // 3. suggestions
    h += "<h2>Suggestions</h2>\n";
    if (in.suggestions.empty()) {
        h += "<p>No suggestions.</p>\n";
    } else {
        h += "<table>\n";
        th(h, {"Severity", "Finding", "Evidence"});
        for (const auto& s : in.suggestions) td(h, {severityBadge(s.severity), esc(s.title), esc(s.evidence)});
        h += "</table>\n";
    }

    // 3b. the data audit (top findings; dismissed ones left out)
    h += "<h2>Data audit</h2>\n";
    if (!in.audit) {
        h += "<p>No audit has been run on this dataset (Overview → Run full audit).</p>\n";
    } else {
        std::vector<const analytics::audit::Finding*> active;
        for (const auto& f : in.audit->findings)
            if (!in.auditDismissed.count(f.id)) active.push_back(&f);
        std::vector<analytics::audit::Finding> copies;
        for (const auto* f : active) copies.push_back(*f);
        const int score = int(analytics::audit::healthScore(copies));
        int crit = 0, warn = 0;
        for (const auto* f : active) crit += f->severity == "critical", warn += f->severity == "warning";
        h += "<p><b>Data health score: " + std::to_string(score) + " / 100</b> · " + std::to_string(crit) + " critical, " + std::to_string(warn) +
             " warnings, " + std::to_string(int(active.size()) - crit - warn) + " for information" + (in.audit->complete ? "" : " (the audit was cancelled part-way)") +
             ". The score is 100 minus 15 points per critical finding and 5 per warning, each scaled by the share of rows it affects and its confidence; at most 40 per category.</p>\n";
        if (!active.empty()) {
            h += "<table>\n";
            th(h, {"Severity", "Category", "Finding", "Evidence", "How it was computed"});
            for (std::size_t i = 0; i < active.size() && i < 10; ++i) {
                const auto& f = *active[i];
                td(h, {severityBadge(f.severity), esc(f.category), esc(f.title), esc(f.evidence.text), esc(f.evidence.method)});
            }
            h += "</table>\n";
            if (active.size() > 10) h += "<p>" + std::to_string(active.size() - 10) + " more findings are in the project (audit.json).</p>\n";
        }
    }

    // 4. statistics
    answers(h, in.answers);  // v1.5 L2: only when some are added
    statistics(h, in.statistics);
    comparisons(h, in.comparisons);  // only when some are saved
    modelResults(h, in);             // the same
    pipelines(h, in.pipelines);      // the same

    // 4b. Discover (v1.2 U8): only the tables the dataset has
    if (!in.discover.empty()) {
        h += "<h2>Discover</h2>\n";
        for (const auto& t : in.discover) {
            h += "<h3>" + esc(t.title) + "</h3>\n";
            if (!t.note.empty()) h += "<p>" + esc(t.note) + "</p>\n";
            h += "<table>\n<tr>";
            for (const auto& c : t.header) h += "<th>" + esc(c) + "</th>";
            h += "</tr>\n";
            for (const auto& r : t.rows) {
                h += "<tr>";
                for (const auto& c : r) h += "<td>" + esc(c) + "</td>";
                h += "</tr>\n";
            }
            h += "</table>\n";
        }
    }

    // 5. charts
    h += "<h2>Charts</h2>\n";
    if (in.charts.empty()) h += "<p>No charts selected.</p>\n";
    int n = 0;
    for (const auto& c : in.charts) {
        ++n;
        h += "<h3>" + esc(c.title) + "</h3>\n";
        if (!c.png.empty())
            // 90%: Qt (the PDF) takes the percentage of the page including the 24 px body margins
            h += "<p><img style=\"max-width:90%\" alt=\"" + esc(c.title) + "\" src=\"data:image/png;base64," + base64(c.png) + "\"></p>\n";
        if (!c.note.empty()) h += "<p><i>" + esc(c.note) + "</i></p>\n";
        if (!c.csv.empty())
            h += "<p><a download=\"chart_" + std::to_string(n) + ".csv\" href=\"data:text/csv;base64," + base64(c.csv) +
                 "\">Values (CSV)</a></p>\n";
    }

    // 6. provenance
    h += "<h2>Provenance</h2>\n<table>\n";
    td(h, {"Project created", esc(in.project.created)});
    td(h, {"Project modified", esc(in.project.modified)});
    td(h, {"App version", esc(in.appVersion)});
    td(h, {"DuckDB version", esc(in.duckdbVersion)});
    td(h, {"Recipe schema", std::to_string(in.recipe.schemaVersion)});
    h += "</table>\n";
    h += "<h3>Sources</h3>\n";
    if (in.sources.empty()) {
        h += "<p>No registered sources.</p>\n";
    } else {
        h += "<table>\n";
        th(h, {"Id", "Path", "Bytes", "Modified (UTC)", "SHA-256"});
        for (const auto& s : in.sources)
            td(h, {esc(s.id), esc(detail::u8(s.path)), count(std::int64_t(s.bytes)), esc(s.modifiedUtc),
                   "<span class=\"mono\">" + esc(s.sha256) + "</span>"});
        h += "</table>\n";
    }
    if (!in.recipe.steps.empty()) {
        h += "<h3>Steps</h3>\n<table>\n";
        th(h, {"Step", "Output", "Created", "Author", "Parameters"});
        for (const auto& s : in.recipe.steps)
            td(h, {esc(s.id), "<span class=\"mono\">" + esc(s.output) + "</span>", esc(s.created), esc(s.author),
                   "<span class=\"mono\">" + esc(compact(s.params)) + "</span>"});
        h += "</table>\n";
    }
    std::string seeds;
    for (const auto& s : in.recipe.steps)
        if (s.params.contains("seed")) seeds += (seeds.empty() ? "" : ", ") + s.id + " = " + std::to_string(std::int64_t(s.params.value("seed").toDouble()));
    h += "<p>Seeds: " + esc(seeds.empty() ? std::string("none") : seeds) + "</p>\n";
    // QUESTIONS #69: which outlier score each text grouping used
    std::string outlierScores;
    for (const auto& s : in.recipe.steps)
        if (s.op == "text.groups")
            outlierScores += (outlierScores.empty() ? "" : "; ") + s.id + " = " +
                             (s.params.value("outlier_score").toString() == QLatin1String("exact")
                                  ? std::string("exact")
                                  : std::string("approximate from 4,096 distinct texts on (the map's neighbour graph), exact below"));
    if (!outlierScores.empty()) h += "<p>Outlier score of text groups: " + esc(outlierScores) + "</p>\n";
    h += "</body>\n</html>\n";
    return h;
}

}  // namespace eda::project
