#include "data/transform/LabelRules.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <map>
#include <optional>
#include <set>

#include "data/duckdb/SqlGate.h"

namespace eda::data::transform {
namespace {

Status bad(const std::string& msg) { return {ErrorCode::InvalidArgument, "label rules: " + msg}; }
Status badReview(const std::string& msg) { return {ErrorCode::InvalidArgument, "review: " + msg}; }
std::string q(const std::string& s) { return quoteIdentifier(s); }

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

bool blank(const std::string& s) { return s.find_first_not_of(" \t\r\n") == std::string::npos; }

// Column names are case-insensitive in DuckDB.
const ColumnInfo* findColumn(const DatasetInfo& base, const std::string& name) {
    for (const auto& c : base.columns)
        if (lower(c.name) == lower(name)) return &c;
    return nullptr;
}

bool isNumericType(const std::string& t) {
    for (const char* p : {"TINYINT", "SMALLINT", "INTEGER", "BIGINT", "HUGEINT", "UTINYINT", "USMALLINT", "UINTEGER", "UBIGINT", "UHUGEINT", "FLOAT", "DOUBLE"})
        if (t == p) return true;
    return t.rfind("DECIMAL", 0) == 0;
}

// Also a safe SQL literal: digits, sign, point and exponent only.
bool plainNumber(const std::string& s) {
    if (s.empty() || s.find_first_not_of("+-.0123456789eE") != std::string::npos) return false;
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    return *end == '\0' && std::isfinite(v);
}

const char* const kRuleColumns[] = {kWeakLabel, kWeakMargin, kWeakRules, kFinalLabel};

// The names of the label columns the app adds; they are not part of a row's content.
bool isLabelColumn(const std::string& name) {
    static const std::set<std::string> names = {kWeakLabel,    kWeakMargin,  kWeakRules,   kFinalLabel, kReviewedLabel,
                                                "text_group", "text_map_x", "text_map_y", "text_outlier", "text_label",
                                                "label_issue", "label_quality", "label_suggested"};
    return names.count(lower(name)) > 0;
}

// SQL: does the rule vote on this row? Never NULL.
std::string voteSql(const LabelRule& r, const DatasetInfo& base) {
    std::string e;
    if (r.kind == "values") {
        const bool numeric = isNumericType(findColumn(base, r.column)->type);
        for (const auto& v : r.values) e += (e.empty() ? "" : ", ") + (numeric ? "(" + v + ")" : quoteLiteral(v));
        e = q(r.column) + " IN (" + e + ")";
    } else if (r.kind == "pattern") {
        e = "regexp_matches(" + q(r.column) + ", " + quoteLiteral(r.pattern) + ", 'i')";
    } else {
        e = "(" + r.condition + ")";
    }
    return "coalesce(" + e + ", false)";
}

// A column name prefix that no column of the dataset starts with.
std::string freePrefix(const DatasetInfo& base) {
    std::string p = "_lr";
    while (std::any_of(base.columns.begin(), base.columns.end(), [&](const ColumnInfo& c) { return lower(c.name).rfind(p, 0) == 0; })) p += "_";
    return p;
}

std::vector<std::string> labelsOf(const std::vector<LabelRule>& rules) {
    std::set<std::string> s;
    for (const auto& r : rules) s.insert(r.label);
    return {s.begin(), s.end()};
}

// A checksum of a row's content. Numbers with a fraction count with 6 significant digits, because a
// mean computed again can differ in its last digits; the factor keeps typical means (12.345 exactly
// between two roundings) away from the rounding limit. Times with a zone count as UTC. Each part
// starts with its length, so ("ab", "c") and ("a", "bc") differ.
std::string rowCheckSql(const DatasetInfo& base, const std::string& alias) {
    std::string all;
    for (const auto& c : base.columns) {
        if (isLabelColumn(c.name)) continue;
        const std::string col = alias + "." + q(c.name);
        std::string v = "CAST(" + col + " AS VARCHAR)";
        if (c.type == "FLOAT" || c.type == "DOUBLE") v = "printf('%.6g', CAST(" + col + " AS DOUBLE) * 0.7390851332151607)";
        else if (c.type == "TIMESTAMP WITH TIME ZONE") v = "CAST(epoch_us(" + col + ") AS VARCHAR)";
        all += (all.empty() ? "" : " || ") + ("coalesce(strlen(" + v + ") || ':' || " + v + ", 'N')");
    }
    return "md5(" + (all.empty() ? std::string("''") : all) + ")";
}

struct Cell {
    std::string text;
    bool null = false;
};
// Every column of `sql` must be VARCHAR.
Result<std::vector<std::vector<Cell>>> fetch(Connection& conn, const std::string& sql, const ExecuteOptions& exec) {
    EDA_ASSIGN_OR_RETURN(QueryResult result, execute(conn, sql, exec));
    std::vector<std::vector<Cell>> out;
    for (;;) {
        EDA_ASSIGN_OR_RETURN(DataChunk chunk, result.fetchChunk());
        if (!chunk.valid()) break;
        for (std::uint64_t r = 0; r < chunk.size(); ++r) {
            std::vector<Cell> row;
            for (std::uint64_t c = 0; c < chunk.columnCount(); ++c) {
                duckdb_vector vec = chunk.vector(c);
                std::uint64_t* validity = duckdb_vector_get_validity(vec);
                if (validity && !duckdb_validity_row_is_valid(validity, r)) {
                    row.push_back({{}, true});
                    continue;
                }
                auto* d = static_cast<duckdb_string_t*>(duckdb_vector_get_data(vec));
                row.push_back({std::string(duckdb_string_t_data(&d[r]), duckdb_string_t_length(d[r])), false});
            }
            out.push_back(std::move(row));
        }
    }
    return out;
}

std::uint64_t toCount(const Cell& c) { return std::strtoull(c.text.c_str(), nullptr, 10); }

std::string decisionValues(const std::vector<ReviewDecision>& decisions) {
    std::string out;
    for (const auto& d : decisions)
        out += (out.empty() ? "(" : ", (") + std::to_string(d.row) + "::BIGINT, " + quoteLiteral(d.check) + ", " +
               (d.label.empty() ? std::string("NULL::VARCHAR") : quoteLiteral(d.label)) + ")";
    return "(VALUES " + out + ") AS d(row_no, row_check, label)";
}

}  // namespace

bool hasRuleLabels(const DatasetInfo& base) {
    return std::all_of(std::begin(kRuleColumns), std::end(kRuleColumns), [&](const char* c) { return findColumn(base, c) != nullptr; });
}

Status validateLabelRules(const std::vector<LabelRule>& rules, const DatasetInfo& base) {
    if (rules.empty()) return bad("add at least one rule");
    if (rules.size() > std::size_t(kMaxLabelRules)) return bad("at most " + std::to_string(kMaxLabelRules) + " rules");
    std::set<std::string> names;
    for (const auto& r : rules) {
        if (blank(r.name)) return bad("give every rule a name");
        const std::string who = "'" + r.name + "': ";
        if (!names.insert(lower(r.name)).second) return bad("two rules are called '" + r.name + "'");
        if (blank(r.label)) return bad(who + "enter the label it votes for");
        if (r.label.size() > std::size_t(kMaxLabelLength)) return bad(who + "the label is too long");
        if (r.kind == "sql") {
            if (blank(r.condition)) return bad(who + "enter a condition");
            continue;
        }
        if (r.kind != "values" && r.kind != "pattern") return bad(who + "unknown kind of rule '" + r.kind + "'");
        const ColumnInfo* col = findColumn(base, r.column);
        if (!col) return bad(who + (r.column.empty() ? "choose a column" : "the dataset has no column '" + r.column + "'"));
        const bool numeric = isNumericType(col->type);
        if (r.kind == "pattern") {
            if (col->type != "VARCHAR") return bad(who + "'" + r.column + "' is " + col->type + ", not a text");
            if (r.pattern.empty()) return bad(who + "enter a text pattern");
            continue;
        }
        if (!numeric && col->type != "VARCHAR") return bad(who + "'" + r.column + "' is " + col->type + ", not a number or a text (use a condition)");
        if (r.values.empty()) return bad(who + "enter at least one value");
        if (r.values.size() > std::size_t(kMaxRuleValues)) return bad(who + "at most " + std::to_string(kMaxRuleValues) + " values");
        for (const auto& v : r.values)
            if (numeric && !plainNumber(v)) return bad(who + "'" + v + "' is not a number");
    }
    if (!hasRuleLabels(base)) {
        for (const char* c : kRuleColumns)
            if (findColumn(base, c)) return bad("the dataset already has a column '" + std::string(c) + "', which would be lost");
    }
    if (const ColumnInfo* c = findColumn(base, kReviewedLabel); c && c->type != "VARCHAR")
        return bad("the column 'reviewed_label' is " + c->type + ", not a text");
    return Status::ok();
}

Status checkLabelRules(Connection& conn, const std::vector<LabelRule>& rules, const DatasetInfo& base, const ExecuteOptions& exec) {
    EDA_RETURN_IF_ERROR(validateLabelRules(rules, base));
    for (const auto& r : rules) {
        Status st;
        if (r.kind == "sql") {
            st = checkRowCondition(conn, r.condition, base.relation, exec);
        } else if (r.kind == "pattern") {
            st = executeStatement(conn, "SELECT regexp_matches('', " + quoteLiteral(r.pattern) + ", 'i')", exec);
        }
        if (!st.isOk()) {
            if (exec.token && exec.token->isCancelled()) return st;
            return bad("'" + r.name + "': " + st.message());
        }
    }
    return Status::ok();
}

Result<std::string> labelRulesSelectSql(const std::vector<LabelRule>& rules, const DatasetInfo& base) {
    EDA_RETURN_IF_ERROR(validateLabelRules(rules, base));
    const std::string p = freePrefix(base);
    const auto labels = labelsOf(rules);
    std::string votes, counts, countList, winner, names;
    std::string drop = p + "_n, " + p + "_s";
    for (std::size_t i = 0; i < rules.size(); ++i) {
        const std::string v = p + "_v" + std::to_string(i);
        votes += ", " + voteSql(rules[i], base) + " AS " + v;
        names += ", CASE WHEN " + v + " THEN " + quoteLiteral(rules[i].name + ": " + rules[i].label) + " END";
        drop += ", " + v;
    }
    for (std::size_t j = 0; j < labels.size(); ++j) {
        const std::string c = p + "_c" + std::to_string(j);
        std::string sum;
        for (std::size_t i = 0; i < rules.size(); ++i)
            if (rules[i].label == labels[j]) sum += (sum.empty() ? "" : " + ") + (p + "_v" + std::to_string(i)) + "::INTEGER";
        counts += ", " + sum + " AS " + c;
        countList += (j ? ", " : "") + c;
        winner += " WHEN " + c + " = " + p + "_s[1] THEN " + quoteLiteral(labels[j]);
        drop += ", " + c;
    }
    if (hasRuleLabels(base))
        for (const char* c : kRuleColumns) drop += ", " + std::string(c);
    // _s: the votes per label, most first (with a 0, so there is always a second); _n: all votes.
    // Only expressions on each row, so the rows keep their order (a linked file has no rowid).
    const std::string weak = "CASE WHEN " + p + "_n = 0 OR " + p + "_s[1] = " + p + "_s[2] THEN NULL::VARCHAR" + winner + " END";
    const std::string final = findColumn(base, kReviewedLabel) ? "coalesce(reviewed_label, " + weak + ")" : weak;
    return "SELECT * EXCLUDE (" + drop + "), " + weak + " AS weak_label, CASE WHEN " + p + "_n > 0 THEN (" + p + "_s[1] - " + p +
           "_s[2])::DOUBLE / " + p + "_n END AS weak_margin, nullif(concat_ws('; '" + names + "), '') AS weak_rules, " + final +
           " AS final_label FROM (SELECT *, list_reverse_sort([0, " + countList + "]) AS " + p + "_s, list_sum([" + countList +
           "])::INTEGER AS " + p + "_n FROM (SELECT *" + counts + " FROM (SELECT *" + votes + " FROM " + base.relation + ")))";
}

Result<LabelRuleReport> labelRuleReport(Connection& conn, const std::vector<LabelRule>& rules, const DatasetInfo& base,
                                        const ExecuteOptions& exec) {
    EDA_RETURN_IF_ERROR(checkLabelRules(conn, rules, base, exec));
    const std::size_t n = rules.size();
    const auto labels = labelsOf(rules);
    // Rows are grouped by which rules vote (one bit per rule) and by the reviewed label: everything
    // else follows from these counts.
    std::string mask, reviewed = "-1";  // -1 = not reviewed, -2 = a label no rule votes for
    for (std::size_t i = 0; i < n; ++i)
        mask += (i ? " + " : "") + voteSql(rules[i], base) + "::BIGINT * " + std::to_string(std::uint64_t(1) << i);
    if (findColumn(base, kReviewedLabel)) {
        reviewed = "CASE WHEN reviewed_label IS NULL THEN -1";
        for (std::size_t j = 0; j < labels.size(); ++j) reviewed += " WHEN reviewed_label = " + quoteLiteral(labels[j]) + " THEN " + std::to_string(j);
        reviewed += " ELSE -2 END";
    }
    EDA_ASSIGN_OR_RETURN(auto groups, fetch(conn,
                                            "SELECT m::VARCHAR, r::VARCHAR, count(*)::VARCHAR FROM (SELECT " + mask + " AS m, " + reviewed +
                                                " AS r FROM " + base.relation + ") GROUP BY m, r",
                                            exec));
    std::vector<int> labelOf(n);
    for (std::size_t i = 0; i < n; ++i) labelOf[i] = int(std::lower_bound(labels.begin(), labels.end(), rules[i].label) - labels.begin());

    LabelRuleReport out;
    out.rules.resize(n);
    out.overlap.assign(n, std::vector<std::uint64_t>(n, 0));
    out.conflict = out.overlap;
    for (const auto& l : labels) out.labels.push_back({l, 0});
    for (const auto& g : groups) {
        const std::uint64_t bits = toCount(g[0]), rows = toCount(g[2]);
        const int truth = std::atoi(g[1].text.c_str());
        out.rows += rows;
        if (!bits) continue;
        out.covered += rows;
        std::vector<std::size_t> voting;
        std::vector<int> perLabel(labels.size(), 0);
        for (std::size_t i = 0; i < n; ++i) {
            if (!(bits >> i & 1)) continue;
            voting.push_back(i);
            ++perLabel[std::size_t(labelOf[i])];
        }
        for (const std::size_t i : voting) {
            RuleStats& s = out.rules[i];
            s.votes += rows;
            if (voting.size() > 1) s.overlaps += rows;
            if (std::size_t(perLabel[std::size_t(labelOf[i])]) < voting.size()) s.conflicts += rows;
            if (truth != -1) {
                s.judged += rows;
                if (truth == labelOf[i]) s.correct += rows;
            }
            for (const std::size_t j : voting) {
                if (i == j) continue;
                out.overlap[i][j] += rows;
                if (labelOf[i] != labelOf[j]) out.conflict[i][j] += rows;
            }
        }
        const auto best = std::max_element(perLabel.begin(), perLabel.end());
        if (std::size_t(*best) < voting.size()) out.conflicted += rows;
        if (std::count(perLabel.begin(), perLabel.end(), *best) > 1) {
            out.tied += rows;
            continue;
        }
        const int winner = int(best - perLabel.begin());
        out.labels[std::size_t(winner)].second += rows;
        if (truth != -1) {
            out.judged += rows;
            if (truth == winner) out.correct += rows;
        }
    }
    return out;
}

Result<ReviewQueue> reviewQueue(Connection& conn, const DatasetInfo& base, int limit, const ExecuteOptions& exec) {
    if (!hasRuleLabels(base)) return badReview("label the rows with rules first");
    const bool reviewedColumn = findColumn(base, kReviewedLabel) != nullptr;
    const std::string isOpen = reviewedColumn ? "b.reviewed_label IS NULL" : "true";
    const std::string rel = base.relation;
    ReviewQueue out;
    EDA_ASSIGN_OR_RETURN(std::int64_t rows, queryInt64(conn, "SELECT count(*) FROM " + rel, exec));
    EDA_ASSIGN_OR_RETURN(std::int64_t open, queryInt64(conn, "SELECT count(*) FROM " + rel + " b WHERE " + isOpen, exec));
    out.open = std::uint64_t(open);
    out.reviewed = std::uint64_t(rows - open);
    EDA_ASSIGN_OR_RETURN(auto labels, fetch(conn,
                                            "SELECT l FROM (SELECT weak_label AS l FROM " + rel + " UNION SELECT final_label FROM " + rel +
                                                ") WHERE l IS NOT NULL ORDER BY l LIMIT 200",
                                            exec));
    for (const auto& l : labels) out.labels.push_back(l[0].text);

    // The label of more than half of the labelled rows of a text group (not of -1, "no group").
    const ColumnInfo* group = findColumn(base, "text_group");
    const bool groups = group && isNumericType(group->type);
    const ColumnInfo* outlier = findColumn(base, "text_outlier");
    const std::string groupJoin =
        groups ? " LEFT JOIN (SELECT text_group AS g, final_label AS l FROM " + rel +
                     " WHERE text_group >= 0 AND final_label IS NOT NULL GROUP BY text_group, final_label "
                     "QUALIFY count(*) * 2 > sum(count(*)) OVER (PARTITION BY text_group)) gl ON gl.g = b.text_group"
               : "";
    const std::string groupLabel = groups ? "gl.l" : "NULL::VARCHAR";
    const std::string outlierScore = outlier && isNumericType(outlier->type) ? "CASE WHEN isfinite(b.text_outlier::DOUBLE) THEN b.text_outlier::DOUBLE END" : "NULL::DOUBLE";
    // v1.2e: rows whose label the label check doubts (label_issue) come right after the conflicts
    const ColumnInfo* issue = findColumn(base, "label_issue");
    const std::string doubtful = issue && issue->type == "BOOLEAN" ? "WHEN b.label_issue THEN 'doubtful' " : "";
    const std::string reason = "CASE WHEN b.weak_margin < 1 THEN 'conflict' " + doubtful + "WHEN b.weak_label IS NOT NULL AND b.weak_label <> " + groupLabel +
                               " THEN 'group' WHEN b.weak_margin IS NULL THEN 'none' ELSE 'agree' END";
    const std::string picked = "SELECT b.rowid AS row_no, " + reason + " AS reason, " + groupLabel + " AS group_label, " + outlierScore +
                               " AS score, b.weak_margin AS margin FROM " + rel + " b" + groupJoin + " WHERE " + isOpen;
    // The order is applied twice: to pick the rows, and to the result (a join does not keep it).
    const std::string order = " ORDER BY CASE reason WHEN 'conflict' THEN 0 WHEN 'doubtful' THEN 1 WHEN 'group' THEN 2 WHEN 'none' THEN 3 ELSE 4 END, "
                              "CASE WHEN reason = 'conflict' THEN margin END, score DESC NULLS LAST, md5(row_no::VARCHAR), row_no";
    std::string values;
    std::vector<std::string> names;
    for (const auto& c : base.columns) {
        if (isLabelColumn(c.name)) continue;
        values += ", left(CAST(b." + q(c.name) + " AS VARCHAR), 5000)";
        names.push_back(c.name);
    }
    EDA_ASSIGN_OR_RETURN(auto items, fetch(conn,
                                           "SELECT p.row_no::VARCHAR, " + rowCheckSql(base, "b") +
                                               ", p.reason, b.weak_label::VARCHAR, p.group_label::VARCHAR, b.weak_rules::VARCHAR, b.weak_margin::VARCHAR" +
                                               values + " FROM (SELECT * FROM (" + picked + ")" + order + " LIMIT " + std::to_string(std::max(1, limit)) +
                                               ") p JOIN " + rel + " b ON b.rowid = p.row_no" + order,
                                           exec));
    for (auto& r : items) {
        ReviewItem it;
        it.row = std::strtoll(r[0].text.c_str(), nullptr, 10);
        it.check = r[1].text;
        it.reason = r[2].text;
        it.weakLabel = r[3].text;
        it.groupLabel = r[4].text;
        it.rules = r[5].text;
        if (!r[6].null) it.margin = std::atof(r[6].text.c_str());
        for (std::size_t i = 0; i < names.size(); ++i) it.values.push_back({names[i], std::move(r[7 + i].text)});
        out.items.push_back(std::move(it));
    }
    return out;
}

Status validateReview(const std::vector<ReviewDecision>& decisions, const DatasetInfo& base) {
    if (!hasRuleLabels(base)) return badReview("label the rows with rules first");
    if (const ColumnInfo* c = findColumn(base, kReviewedLabel); c && c->type != "VARCHAR")
        return badReview("the column 'reviewed_label' is " + c->type + ", not a text");
    if (decisions.empty()) return badReview("no row was reviewed");
    if (decisions.size() > std::size_t(kMaxReviewedRows)) return badReview("at most " + std::to_string(kMaxReviewedRows) + " rows at a time");
    std::set<std::int64_t> rows;
    for (const auto& d : decisions) {
        if (d.row < 0) return badReview("a row number is negative");
        if (!rows.insert(d.row).second) return badReview("row " + std::to_string(d.row) + " is listed twice");
        if (d.check.empty()) return badReview("row " + std::to_string(d.row) + " has no checksum");
        if (!d.label.empty() && blank(d.label)) return badReview("a label is blank");
        if (d.label.size() > std::size_t(kMaxLabelLength)) return badReview("a label is too long");
    }
    return Status::ok();
}

Result<std::string> reviewSelectSql(const std::vector<ReviewDecision>& decisions, const DatasetInfo& base) {
    EDA_RETURN_IF_ERROR(validateReview(decisions, base));
    const bool had = findColumn(base, kReviewedLabel) != nullptr;
    const std::string reviewed = "CASE WHEN d.row_no IS NOT NULL AND d.row_check = " + rowCheckSql(base, "b") + " THEN d.label ELSE " +
                                 (had ? "b.reviewed_label" : "NULL::VARCHAR") + " END";
    return "SELECT b.* EXCLUDE (final_label" + std::string(had ? ", reviewed_label" : "") + "), " + reviewed + " AS reviewed_label, coalesce(" +
           reviewed + ", b.weak_label) AS final_label FROM " + base.relation + " b LEFT JOIN " + decisionValues(decisions) +
           " ON d.row_no = b.rowid ORDER BY b.rowid";
}

Result<std::uint64_t> staleDecisions(Connection& conn, const std::vector<ReviewDecision>& decisions, const DatasetInfo& base,
                                     const ExecuteOptions& exec) {
    EDA_RETURN_IF_ERROR(validateReview(decisions, base));
    EDA_ASSIGN_OR_RETURN(std::int64_t fit, queryInt64(conn,
                                                      "SELECT count(*) FROM " + base.relation + " b JOIN " + decisionValues(decisions) +
                                                          " ON d.row_no = b.rowid WHERE d.row_check = " + rowCheckSql(base, "b"),
                                                      exec));
    return decisions.size() - std::uint64_t(fit);
}

}  // namespace eda::data::transform
