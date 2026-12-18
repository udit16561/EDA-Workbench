#include "project/ReportDiscover.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>

#include "analytics/Anomalies.h"
#include "analytics/Clusters.h"
#include "data/transform/TextExtract.h"
#include "data/transform/TextGroups.h"
#include "data/transform/TextSimilar.h"
#include "project/StepParams.h"

namespace eda::project {
namespace {

constexpr std::size_t kMaxColumnsShown = 6, kTopRows = 10, kMaxGroups = 20;

bool has(const data::DatasetInfo& ds, const std::string& name) {
    return std::any_of(ds.columns.begin(), ds.columns.end(), [&](const data::ColumnInfo& c) { return c.name == name; });
}

std::string count(std::uint64_t n) {
    std::string s = std::to_string(n);
    for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(std::size_t(i), ",");
    return s;
}

std::string number(double v) {
    if (!std::isfinite(v)) return "—";
    char buf[32];
    std::snprintf(buf, sizeof buf, std::fabs(v) >= 1e5 || (v != 0 && std::fabs(v) < 1e-3) ? "%.3g" : "%.4g", v);
    return buf;
}

std::string percent(double share) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%.1f %%", 100 * share);
    return buf;
}

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    std::size_t from = 0;
    for (std::size_t at = s.find(sep); at != std::string::npos; at = s.find(sep, from = at + 1)) out.push_back(s.substr(from, at - from));
    out.push_back(s.substr(from));
    return out;
}

Result<std::optional<ReportTable>> clusters(data::Connection& conn, const data::DatasetInfo& ds, const std::vector<std::string>& columns,
                                            const data::ExecuteOptions& exec) {
    if (!has(ds, "cluster") || columns.empty()) return std::optional<ReportTable>{};
    EDA_ASSIGN_OR_RETURN(analytics::ClusterProfile p, analytics::profileClusters(conn, ds, columns, "cluster", exec));
    ReportTable t;
    t.title = "Clusters";
    const std::size_t shown = std::min(p.columns.size(), kMaxColumnsShown);
    t.note = count(p.rows - p.unassigned) + " rows in " + std::to_string(p.clusters.size()) + " clusters" +
             (p.unassigned ? ", " + count(p.unassigned) + " without one (a missing value)" : std::string()) +
             ". Averages per cluster; \"What sets it apart\" names the columns furthest from the overall average (in standard deviations).";
    t.header = {"Cluster", "Rows", "Share"};
    for (std::size_t j = 0; j < shown; ++j) t.header.push_back(p.columns[j].name + " (average)");
    t.header.push_back("What sets it apart");
    for (const auto& c : p.clusters) {
        std::vector<std::string> row{c.label, count(c.size), percent(c.share)};
        for (std::size_t j = 0; j < shown; ++j) row.push_back(number(c.mean[j]));
        std::string apart;
        for (std::size_t j : c.distinguishing)
            apart += (apart.empty() ? "" : ", ") + p.columns[j].name + (c.diff[j] > 0 ? " higher (+" : " lower (") + number(c.diff[j]) + ")";
        row.push_back(apart.empty() ? "close to the average" : apart);
        t.rows.push_back(std::move(row));
    }
    return std::optional<ReportTable>(std::move(t));
}

Result<std::optional<ReportTable>> anomalies(data::Connection& conn, const data::DatasetInfo& ds, const std::vector<std::string>& columns,
                                             const data::ExecuteOptions& exec) {
    if (!has(ds, "anomaly_score") || !has(ds, "is_anomaly") || columns.empty()) return std::optional<ReportTable>{};
    EDA_ASSIGN_OR_RETURN(analytics::AnomalyProfile p, analytics::profileAnomalies(conn, ds, columns, kTopRows, exec));
    ReportTable t;
    t.title = "Unusual rows";
    t.note = count(p.flagged) + " of " + count(p.scored) + " scored rows are flagged as unusual. The " + std::to_string(p.top.size()) +
             " highest scores, each with the columns that make it unusual (value, and robust z: distance from the median in robust standard deviations).";
    t.header = {"Row", "Score", "Flagged", "Why"};
    for (const auto& r : p.top) {
        std::string why;
        for (const auto& reason : r.reasons) why += (why.empty() ? "" : "; ") + reason.column + " = " + number(reason.value) + " (z " + number(reason.z) + ")";
        t.rows.push_back({count(r.rowid), number(r.score), r.flagged ? "yes" : "no", why});
    }
    return std::optional<ReportTable>(std::move(t));
}

Result<std::optional<ReportTable>> textGroups(data::Connection& conn, const data::DatasetInfo& ds, const data::ExecuteOptions& exec) {
    if (!has(ds, data::transform::kTextGroupColumn)) return std::optional<ReportTable>{};
    const bool labels = has(ds, "text_label");
    const std::string label = labels ? "coalesce(any_value(text_label) FILTER (WHERE text_label IS NOT NULL), '')" : "''";
    EDA_ASSIGN_OR_RETURN(std::string all, data::queryString(conn,
        "SELECT coalesce(string_agg(coalesce(CAST(g AS VARCHAR), '') || chr(31) || CAST(n AS VARCHAR) || chr(31) || l, chr(30) ORDER BY n DESC, g), '') || chr(29) || "
        "CAST((SELECT count(*) FROM " + ds.relation + ") AS VARCHAR) FROM (SELECT text_group AS g, count(*) AS n, " + label + " AS l FROM " + ds.relation +
        " GROUP BY text_group ORDER BY n DESC, g LIMIT " + std::to_string(kMaxGroups) + ")", exec));
    const auto parts = split(all, '\x1d');
    const double rows = parts.size() == 2 ? std::stod(parts[1]) : 0;
    ReportTable t;
    t.title = "Text groups";
    t.note = "Rows per group of similar texts (the largest " + std::to_string(kMaxGroups) + "); group -1 = texts that fit no group, empty = no text.";
    t.header = {"Group", "Rows", "Share"};
    if (labels) t.header.push_back("Label");
    if (!parts.empty() && !parts[0].empty())
        for (const auto& g : split(parts[0], '\x1e')) {
            const auto f = split(g, '\x1f');
            if (f.size() != 3) continue;
            std::vector<std::string> row{f[0], count(std::stoull(f[1])), rows > 0 ? percent(std::stod(f[1]) / rows) : "—"};
            if (labels) row.push_back(f[2]);
            t.rows.push_back(std::move(row));
        }
    return std::optional<ReportTable>(std::move(t));
}

// The columns made by text.extract and text.fields steps of the recipe that the dataset has, and how many rows have a value.
Result<std::optional<ReportTable>> extraction(data::Connection& conn, const data::DatasetInfo& ds, const Recipe& recipe, const data::ExecuteOptions& exec) {
    std::vector<std::pair<std::string, std::string>> made;  // what, column
    for (const auto& step : recipe.steps) {
        if (!step.enabled) continue;
        std::vector<std::string> cols;
        std::string what;
        if (step.op == "text.extract") {
            if (auto s = textExtractSpecFromParams(step.params)) {
                cols = data::transform::textExtractColumns(*s);
                what = s->kind == "features" ? "Text features of " + s->column : "Pattern in " + s->column;
            }
        } else if (step.op == "text.fields") {
            if (auto s = textFieldsSpecFromParams(step.params)) {
                for (const auto& f : s->fields) cols.push_back(f.first);
                what = "Fields (Assistant) from " + s->column;
            }
        }
        for (const auto& c : cols)
            if (has(ds, c) && std::none_of(made.begin(), made.end(), [&](const auto& m) { return m.second == c; })) made.emplace_back(what, c);
    }
    if (made.empty()) return std::optional<ReportTable>{};
    std::string sql = "SELECT concat_ws(',', count(*)";
    for (const auto& m : made) sql += ", count(" + data::quoteIdentifier(m.second) + ")";
    EDA_ASSIGN_OR_RETURN(std::string counts, data::queryString(conn, sql + ") FROM " + ds.relation, exec));
    const auto n = split(counts, ',');
    if (n.size() != made.size() + 1) return Status{ErrorCode::Internal, "the extraction counts could not be read"};
    const double rows = std::stod(n[0]);
    ReportTable t;
    t.title = "Extracted from text";
    t.note = "Each column taken out of a text column, and how many of the " + count(std::uint64_t(rows)) + " rows have a value.";
    t.header = {"Step", "Column", "Rows with a value", "Share"};
    for (std::size_t i = 0; i < made.size(); ++i)
        t.rows.push_back({made[i].first, made[i].second, count(std::stoull(n[i + 1])), rows > 0 ? percent(std::stod(n[i + 1]) / rows) : "—"});
    return std::optional<ReportTable>(std::move(t));
}

}  // namespace

Result<std::vector<ReportTable>> discoverReportTables(data::Connection& conn, const data::DatasetInfo& ds, const Recipe& recipe,
                                                      const std::vector<std::string>& clusterColumns,
                                                      const std::vector<std::string>& anomalyColumns, const data::ExecuteOptions& exec) {
    std::vector<ReportTable> out;
    EDA_ASSIGN_OR_RETURN(auto c, clusters(conn, ds, clusterColumns, exec));
    if (c) out.push_back(std::move(*c));
    EDA_ASSIGN_OR_RETURN(auto a, anomalies(conn, ds, anomalyColumns, exec));
    if (a) out.push_back(std::move(*a));
    EDA_ASSIGN_OR_RETURN(auto g, textGroups(conn, ds, exec));
    if (g) out.push_back(std::move(*g));
    EDA_ASSIGN_OR_RETURN(auto x, extraction(conn, ds, recipe, exec));
    if (x) out.push_back(std::move(*x));
    return out;
}

}  // namespace eda::project
