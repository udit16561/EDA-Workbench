#include "analytics/SplitCheck.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "analytics/StatSql.h"

namespace eda::analytics {
namespace {

using data::quoteIdentifier;
using data::transform::SplitMethod;
using stats::detail::fetch;

std::string q(const std::string& s) { return quoteIdentifier(s); }

bool isNumericType(const std::string& t) {
    for (const char* p : {"TINYINT", "SMALLINT", "INTEGER", "BIGINT", "HUGEINT", "UTINYINT", "USMALLINT", "UINTEGER", "UBIGINT", "FLOAT",
                          "DOUBLE", "REAL"}) {
        if (t == p) return true;
    }
    return t.rfind("DECIMAL", 0) == 0;
}

std::string count(double v) {
    std::string s = std::to_string(static_cast<long long>(v));
    for (int at = int(s.size()) - 3; at > 0; at -= 3) s.insert(std::size_t(at), ",");
    return s;
}
std::string rowsText(double n) { return count(n) + (n == 1 ? " row" : " rows"); }
std::string percent(double part, double whole) {
    char b[32];
    std::snprintf(b, sizeof b, "%.1f %%", whole > 0 ? 100.0 * part / whole : 0.0);
    return b;
}
std::string fixed(double v, int digits) {
    char b[64];
    std::snprintf(b, sizeof b, "%.*f", digits, v);
    return b;
}

void add(SplitCheck& c, AuditLevel level, std::string title, std::string detail) {
    c.items.push_back({level, std::move(title), std::move(detail)});
}

}  // namespace

Result<SplitCheck> checkSplit(data::Connection& conn, const data::transform::SplitSpec& spec, const data::DatasetInfo& made,
                              const data::ExecuteOptions& exec) {
    SplitCheck c;
    const std::string rel = made.relation, s = q(spec.column);
    const std::string assigned = " WHERE " + s + " IS NOT NULL";
    const std::string heldOut = s + " <> 'train'";
    for (int i = 0; i < 3; ++i) c.parts[i].name = data::transform::kSplitNames[i];

    // sizes (and time ranges)
    const std::string t = spec.time.empty() ? std::string() : q(spec.time);
    const std::string range = t.empty() ? "NULL::VARCHAR, NULL::VARCHAR" : "CAST(min(" + t + ") AS VARCHAR), CAST(max(" + t + ") AS VARCHAR)";
    EDA_ASSIGN_OR_RETURN(auto sizes, fetch(conn, "SELECT coalesce(" + s + ", ''), " + range + ", CAST(count(*) AS DOUBLE) FROM " + rel + " GROUP BY 1", 3, exec));
    for (const auto& r : sizes) {
        c.rows += r.v[0];
        if (r.k[0].empty()) c.unassigned += r.v[0];
        for (auto& p : c.parts)
            if (p.name == r.k[0]) {
                p.rows = r.v[0];
                p.from = r.k[1];
                p.to = r.k[2];
            }
    }
    c.heldOut = c.parts[1].rows + c.parts[2].rows;
    const int percents[3] = {spec.trainPercent, spec.validationPercent, spec.testPercent};
    std::string sizesText;
    for (int i = 0; i < 3; ++i) {
        if (percents[i] == 0) continue;
        sizesText += (sizesText.empty() ? "" : ", ") + c.parts[i].name + " " + rowsText(c.parts[i].rows) + " (" +
                     percent(c.parts[i].rows, c.rows - c.unassigned) + ")";
        if (c.parts[i].rows == 0 && c.rows > c.unassigned) {
            const char* why = spec.method == SplitMethod::Group           ? "there are too few groups; lower the share of train or use more groups"
                              : spec.method == SplitMethod::Chronological ? "too few different times"
                                                                          : "too few rows";
            add(c, AuditLevel::Warning, c.parts[i].name + " has no rows", std::string("Its share is ") + std::to_string(percents[i]) + " %, but " + why + ".");
        }
    }
    add(c, AuditLevel::Passed, "Split sizes", sizesText + ".");
    if (c.unassigned > 0)
        add(c, AuditLevel::Note, rowsText(c.unassigned) + " in no split",
            "They have no time ('" + spec.time + "' is empty), so they cannot be placed before or after the others; their split is empty.");

    // repeated rows: every column but the split and the target
    std::string values;
    for (const auto& col : made.columns)
        if (col.name != spec.column && col.name != spec.target) values += ", " + q(col.name);
    if (!values.empty() && c.heldOut > 0) {
        EDA_ASSIGN_OR_RETURN(double repeated,
                             data::queryDouble(conn, "WITH x AS (SELECT " + s + " AS s, hash(0" + values + ") AS h FROM " + rel + assigned +
                                                         ") SELECT CAST(count(*) AS DOUBLE) FROM x WHERE s <> 'train' AND h IN (SELECT h FROM x WHERE s = 'train')",
                                               exec));
        c.repeatedRows = repeated;
        if (repeated > 0)
            add(c, AuditLevel::Warning, rowsText(repeated) + " of validation and test also in train",
                percent(repeated, c.heldOut) + " of the held-out rows have exactly the same values as a train row (every column but '" + spec.column +
                    "'" + (spec.target.empty() ? "" : " and the target") + "). A model that remembers them looks better than it is; remove the repeats first.");
        else
            add(c, AuditLevel::Passed, "No repeated rows", "No validation or test row has the same values as a train row.");
    }

    // shared groups
    if (!spec.group.empty() && c.heldOut > 0) {
        const std::string g = "hash(" + q(spec.group) + ")";
        EDA_ASSIGN_OR_RETURN(auto gr, fetch(conn,
                                            "WITH x AS (SELECT DISTINCT " + g + " AS g, " + s + " AS s FROM " + rel + assigned +
                                                "), tr AS (SELECT g FROM x WHERE s = 'train') SELECT CAST(count(DISTINCT g) AS DOUBLE), "
                                                "CAST(count(DISTINCT g) FILTER (WHERE s <> 'train' AND g IN (SELECT g FROM tr)) AS DOUBLE), "
                                                "(SELECT CAST(count(*) AS DOUBLE) FROM " + rel + " WHERE " + heldOut + " AND " + g +
                                                " IN (SELECT g FROM tr)) FROM x",
                                            0, exec));
        c.groups = gr.at(0).v[0];
        c.sharedGroups = gr.at(0).v[1];
        c.rowsInSharedGroups = gr.at(0).v[2];
        const std::string what = count(c.sharedGroups) + " of " + count(c.groups) + " values of '" + spec.group + "'";
        if (c.sharedGroups == 0) {
            add(c, AuditLevel::Passed, "No shared groups", "Every value of '" + spec.group + "' is in one split only.");
        } else if (spec.method == SplitMethod::Chronological) {
            add(c, AuditLevel::Note, what + " in train and in validation or test",
                "Expected in a split by time: the model is tested on later data of the same groups. To test it on new groups, split by group.");
        } else {
            add(c, AuditLevel::Warning, what + " in train and in validation or test",
                percent(c.rowsInSharedGroups, c.heldOut) + " of the held-out rows belong to a group that train also has. Rows of one group are alike, so "
                "the scores will be too good for new groups. Split by group.");
        }
    }

    // time overlap
    if (!t.empty() && c.heldOut > 0 && c.parts[0].rows > 0) {
        EDA_ASSIGN_OR_RETURN(double before, data::queryDouble(conn, "SELECT CAST(count(*) AS DOUBLE) FROM " + rel + " WHERE " + heldOut + " AND " + t +
                                                                        " <= (SELECT max(" + t + ") FROM " + rel + " WHERE " + s + " = 'train')",
                                                              exec));
        c.rowsBeforeTrainEnd = before;
        if (before == 0) {
            add(c, AuditLevel::Passed, "Validation and test come after train", "Train ends at " + c.parts[0].to + "; every held-out row is later.");
        } else {
            const std::string title = rowsText(before) + " of validation and test before the end of train";
            const std::string detail = percent(before, c.heldOut) + " of the held-out rows are not later than the newest train row (" + c.parts[0].to + ")";
            if (spec.method == SplitMethod::Group)
                add(c, AuditLevel::Note, title, detail + ". Fine for testing on new groups; to forecast, split by time.");
            else
                add(c, AuditLevel::Warning, title,
                    detail + ": the model learns from rows that come after the ones it is tested on, and neighbouring rows of a series are alike. Split by time.");
        }
    }

    // classes
    if (!spec.target.empty()) {
        const std::string y = q(spec.target);
        EDA_ASSIGN_OR_RETURN(double levels, data::queryDouble(conn, "SELECT CAST(count(DISTINCT " + y + ") AS DOUBLE) FROM " + rel + assigned, exec));
        if (levels <= kMaxSplitClasses) {
            EDA_ASSIGN_OR_RETURN(auto rows, fetch(conn, "SELECT CAST(" + y + " AS VARCHAR), CAST(count(*) FILTER (WHERE " + s +
                                                            " = 'train') AS DOUBLE), CAST(count(*) FILTER (WHERE " + s +
                                                            " = 'validation') AS DOUBLE), CAST(count(*) FILTER (WHERE " + s + " = 'test') AS DOUBLE) FROM " +
                                                            rel + assigned + " GROUP BY 1 ORDER BY count(*) DESC, 1",
                                                  1, exec));
            std::string missing;
            for (const auto& r : rows) {
                SplitClass k;
                k.level = r.k[0];
                for (int i = 0; i < 3; ++i) k.rows[i] = r.v[std::size_t(i)];
                if (k.rows[0] == 0 && k.rows[1] + k.rows[2] > 0) missing += (missing.empty() ? "'" : ", '") + (k.level.empty() ? "(empty)" : k.level) + "'";
                c.classes.push_back(std::move(k));
            }
            if (!missing.empty())
                add(c, AuditLevel::Warning, "Classes that train does not have",
                    missing + " of '" + spec.target + "' appear in validation or test but not in train, so a model cannot learn them.");
            else if (c.heldOut > 0)
                add(c, AuditLevel::Passed, "Every class is in train", "Train has every value of '" + spec.target + "' that validation and test have.");
        }
    }

    // copies of the target
    const data::ColumnInfo* target = nullptr;
    for (const auto& col : made.columns)
        if (col.name == spec.target) target = &col;
    if (target && isNumericType(target->type)) {
        std::vector<std::string> cols;
        std::string sql;
        for (const auto& col : made.columns) {
            if (col.name == spec.target || col.name == spec.column || !isNumericType(col.type) || int(cols.size()) >= kMaxTargetCopyColumns) continue;
            sql += std::string(sql.empty() ? "" : ", ") + "corr(CAST(" + q(col.name) + " AS DOUBLE), CAST(" + q(spec.target) + " AS DOUBLE))";
            cols.push_back(col.name);
        }
        if (!cols.empty()) {
            EDA_ASSIGN_OR_RETURN(auto r, fetch(conn, "SELECT " + sql + " FROM " + rel + " WHERE " + s + " = 'train'", 0, exec));
            for (std::size_t i = 0; i < cols.size(); ++i)
                if (std::isfinite(r.at(0).v[i]) && std::abs(r.at(0).v[i]) >= kTargetCopyR) c.targetCopies.emplace_back(cols[i], r.at(0).v[i]);
            for (const auto& [col, rr] : c.targetCopies)
                add(c, AuditLevel::Warning, "'" + col + "' almost copies the target",
                    "It moves with '" + spec.target + "' almost exactly in train (r = " + fixed(rr, 3) +
                        "). If it is only known after the target, leave it out of the model's inputs.");
        }
    }

    std::stable_sort(c.items.begin(), c.items.end(), [](const AuditItem& a, const AuditItem& b) {
        auto rank = [](AuditLevel l) { return l == AuditLevel::Warning ? 0 : l == AuditLevel::Note ? 1 : 2; };
        return rank(a.level) < rank(b.level);
    });
    return c;
}

}  // namespace eda::analytics
