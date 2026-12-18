#include "analytics/ModelAdvisor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numeric>
#include <regex>

#include "data/transform/Pca.h"

namespace eda::analytics {

namespace {

using data::quoteIdentifier;
using data::rules::ColumnRole;

Status bad(const std::string& msg) { return {ErrorCode::InvalidArgument, "model advisor: " + msg}; }

bool isNumber(const std::string& type) { return data::transform::isPcaColumnType(type); }
bool isTime(const std::string& type) { return type.rfind("TIMESTAMP", 0) == 0 || type == "DATE"; }
bool isCategory(const std::string& type) { return type == "VARCHAR" || type == "BOOLEAN" || type.rfind("ENUM", 0) == 0; }

const data::ColumnInfo* find(const data::DatasetInfo& base, const std::string& name) {
    const auto it = std::find_if(base.columns.begin(), base.columns.end(), [&](const data::ColumnInfo& c) { return c.name == name; });
    return it == base.columns.end() ? nullptr : &*it;
}

std::string num(const std::string& column) { return "CAST(" + quoteIdentifier(column) + " AS DOUBLE)"; }
// Text without surrounding spaces; NULL when nothing is left.
std::string txt(const std::string& column) { return "nullif(trim(CAST(" + quoteIdentifier(column) + " AS VARCHAR)), '')"; }
std::string numOrNull(const std::string& column) { return "CASE WHEN isfinite(" + num(column) + ") THEN " + num(column) + " END"; }
std::string timeValue(const data::ColumnInfo& c) {
    // A time zone stays one: as local time, the autumn hour would come twice.
    return c.type == "TIMESTAMP WITH TIME ZONE" ? quoteIdentifier(c.name) : "CAST(" + quoteIdentifier(c.name) + " AS TIMESTAMP)";
}

// The rows that can be used: a target and, when chosen, a time and a group.
std::string usableRows(const AdvisorPlan& plan, const data::DatasetInfo& base) {
    std::string where = plan.task == ModelTask::Regression ? "coalesce(isfinite(" + num(plan.target) + "), false)" : txt(plan.target) + " IS NOT NULL";
    if (!plan.time.empty()) where += " AND coalesce(isfinite(" + timeValue(*find(base, plan.time)) + "), false)";
    if (!plan.group.empty()) where += " AND " + txt(plan.group) + " IS NOT NULL";
    return where;
}

struct Row {
    std::string name;
    std::vector<double> v;
};
// Rows of one text and then DOUBLE values (NULL -> NaN).
Result<std::vector<Row>> fetch(data::Connection& conn, const std::string& sql, const data::ExecuteOptions& exec) {
    EDA_ASSIGN_OR_RETURN(data::QueryResult qr, data::execute(conn, sql, exec));
    std::vector<Row> out;
    for (;;) {
        EDA_ASSIGN_OR_RETURN(data::DataChunk c, qr.fetchChunk());
        if (!c.valid()) return out;
        for (std::uint64_t r = 0; r < c.size(); ++r) {
            Row row;
            for (std::uint64_t i = 0; i < c.columnCount(); ++i) {
                duckdb_vector vec = c.vector(i);
                std::uint64_t* validity = duckdb_vector_get_validity(vec);
                const bool valid = !validity || duckdb_validity_row_is_valid(validity, r);
                if (i > 0) {
                    row.v.push_back(valid ? static_cast<const double*>(duckdb_vector_get_data(vec))[r] : std::numeric_limits<double>::quiet_NaN());
                } else if (valid) {
                    auto* s = static_cast<duckdb_string_t*>(duckdb_vector_get_data(vec));
                    row.name.assign(duckdb_string_t_data(&s[r]), duckdb_string_t_length(s[r]));
                }
            }
            out.push_back(std::move(row));
        }
    }
}

std::string count(std::uint64_t v) {
    std::string s = std::to_string(v);
    for (int at = int(s.size()) - 3; at > 0; at -= 3) s.insert(std::size_t(at), ",");
    return s;
}
std::string rowsText(std::uint64_t n) { return count(n) + (n == 1 ? " row" : " rows"); }
std::string fixed(double v, int digits) {
    char b[64];
    std::snprintf(b, sizeof b, "%.*f", digits, v);
    return b;
}
std::string number(double v) {
    char b[64];
    std::snprintf(b, sizeof b, "%.4g", v);
    return b;
}
std::string percent(double share) { return (share > 0 && share < 0.001) ? std::string("less than 0.1%") : fixed(100 * share, 1) + "%"; }
std::string quoted(const std::vector<std::string>& names) {
    std::string out;
    for (const auto& n : names) out += (out.empty() ? "'" : ", '") + n + "'";
    return out;
}

// Columns that the app computed from all rows, also after windows, outlier flags and joins (v1.2 U8: the
// near-duplicate groups and the log templates are learned from all rows too; their param_N are the row's own values).
bool madeFromAllRows(const std::string& name) {
    static const std::regex re("(pc[0-9]+|text_(group|map_x|map_y|outlier|label)|near_dup_group|template(_id)?|weak_(label|margin|rules)|reviewed_label|final_label|"
                               "label_(issue|quality|suggested))(_mean|_min|_max|_std|_nulls|_outlier|_right)*",
                               std::regex::icase | std::regex::optimize);
    return std::regex_match(name, re);
}
// v1.2 U1: Discover columns: fitted from all rows unless the plan says the step used the train split only.
bool fittedOnAllRows(const std::string& name, const AdvisorPlan& plan) {
    static const std::regex re("(cluster(_distance|_prob)?|anomaly_score|is_anomaly|map_x|map_y)(_mean|_min|_max|_std|_nulls|_outlier|_right)*",
                               std::regex::icase | std::regex::optimize);
    return std::regex_match(name, re) && plan.trainFitted.count(name) == 0;
}
bool isFlag(const std::string& name) {
    static const std::regex re("flag_.*|.+_outlier(_right)*", std::regex::icase | std::regex::optimize);
    return std::regex_match(name, re);
}
// "flow_mean" -> "flow": the columns of a time window that come from the same signal.
std::string signal(const std::string& name) {
    for (const std::string suffix : {"_mean", "_min", "_max", "_std", "_nulls"}) {
        if (name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0)
            return name.substr(0, name.size() - suffix.size());
    }
    return {};
}

std::vector<const ModelInput*> pick(const AdvisorFacts& facts, const std::vector<std::string>& chosen) {
    std::vector<const ModelInput*> out;
    for (const auto& i : facts.inputs) {
        if (std::find(chosen.begin(), chosen.end(), i.column) != chosen.end()) out.push_back(&i);
    }
    return out;
}

}  // namespace

const char* toString(ModelTask t) { return t == ModelTask::Classification ? "classification" : "regression"; }

const char* toString(Confirmation c) {
    switch (c) {
        case Confirmation::Target: return "target";
        case Confirmation::Task: return "task";
        case Confirmation::Time: return "time";
        case Confirmation::Groups: return "groups";
        case Confirmation::Validation: return "validation";
    }
    return "";
}

const char* toString(ModelValidation v) {
    switch (v) {
        case ModelValidation::Random: return "random";
        case ModelValidation::Chronological: return "chronological";
        case ModelValidation::Group: return "group";
        case ModelValidation::ChronologicalGroup: return "chronological_group";
    }
    return "";
}

ModelValidation validationFor(const AdvisorPlan& p) {
    if (p.time.empty()) return p.group.empty() ? ModelValidation::Random : ModelValidation::Group;
    return p.group.empty() ? ModelValidation::Chronological : ModelValidation::ChronologicalGroup;
}

bool isTargetType(const std::string& type) { return isNumber(type) || isCategory(type); }

Status checkPlan(const AdvisorPlan& p, const data::DatasetInfo& base) {
    std::string open;
    for (const Confirmation c : kConfirmations) {
        if (!p.confirmed.count(c)) open += (open.empty() ? "" : ", ") + std::string(toString(c));
    }
    if (!open.empty()) return bad("not confirmed yet: " + open);
    const data::ColumnInfo* target = find(base, p.target);
    if (!target) return bad("no column '" + p.target + "'");
    if (!isTargetType(target->type)) return bad("'" + p.target + "' cannot be a target; choose a number, a text or a true/false column");
    if (p.task == ModelTask::Regression && !isNumber(target->type)) return bad("'" + p.target + "' is not a number; predict its class instead");
    if (!p.time.empty()) {
        const data::ColumnInfo* time = find(base, p.time);
        if (!time) return bad("no column '" + p.time + "'");
        if (!isTime(time->type)) return bad("'" + p.time + "' is not a date or time column");
    }
    if (!p.group.empty() && !find(base, p.group)) return bad("no column '" + p.group + "'");
    if (p.group == p.target || (!p.time.empty() && (p.time == p.group || p.time == p.target)))
        return bad("the target, the time and the group must be different columns");
    if (p.folds < 2 || p.folds > 10) return bad("choose 2 to 10 folds");
    return Status::ok();
}

Result<TargetFacts> inspectTarget(data::Connection& conn, const data::DatasetInfo& base, const std::string& column, const data::ExecuteOptions& exec) {
    const data::ColumnInfo* c = find(base, column);
    if (!c) return bad("no column '" + column + "'");
    if (!isTargetType(c->type)) return bad("'" + column + "' cannot be a target; choose a number, a text or a true/false column");
    TargetFacts f;
    f.number = isNumber(c->type);
    const std::string value = f.number ? numOrNull(column) : txt(column);
    EDA_ASSIGN_OR_RETURN(auto sums, fetch(conn, "SELECT '', count(*)::DOUBLE, count(v)::DOUBLE, count(DISTINCT v)::DOUBLE, "
                                                "coalesce(bool_and(v IS NULL OR " + std::string(f.number ? "v = floor(v)" : "true") +
                                                    "), true)::INTEGER::DOUBLE FROM (SELECT " + value + " AS v FROM " + base.relation + ")", exec));
    if (sums.size() != 1 || sums[0].v.size() != 4) return Status{ErrorCode::Internal, "model advisor: expected one row"};
    f.rows = std::uint64_t(sums[0].v[0]);
    f.usable = std::uint64_t(sums[0].v[1]);
    f.distinct = std::uint64_t(sums[0].v[2]);
    const bool whole = sums[0].v[3] != 0;
    if (f.distinct < 2) return bad("'" + column + "' has " + (f.distinct ? "only one value" : "no values") + "; there is nothing to predict");
    if (f.distinct <= kMaxClasses) {
        EDA_ASSIGN_OR_RETURN(auto classes, fetch(conn, "SELECT " + txt(column) + " AS c, count(*)::DOUBLE AS n FROM " + base.relation + " WHERE " +
                                                           txt(column) + " IS NOT NULL GROUP BY 1 ORDER BY n DESC, c LIMIT " +
                                                           std::to_string(kMaxClasses), exec));
        for (auto& r : classes) f.classes.emplace_back(r.name, std::uint64_t(r.v[0]));
    }
    if (!f.number) {
        f.proposed = ModelTask::Classification;
        f.reason = "'" + column + "' holds " + count(f.distinct) + " different texts, so each one is a class.";
    } else if (f.distinct == 2 || (whole && f.distinct <= 10 && f.distinct * 20 <= f.usable)) {
        f.proposed = ModelTask::Classification;
        f.reason = "'" + column + "' holds only " + count(f.distinct) + " different " + (whole ? "whole " : "") +
                   "numbers, so they are probably classes. If they are amounts, or steps of a scale, predict a number instead.";
    } else {
        f.reason = "'" + column + "' holds " + count(f.distinct) + " different numbers, so it is probably an amount.";
    }
    return f;
}

Result<AdvisorFacts> inspectInputs(data::Connection& conn, const data::DatasetInfo& base, const data::rules::Roles& roles, const AdvisorPlan& plan,
                                   const data::ExecuteOptions& exec) {
    EDA_RETURN_IF_ERROR(checkPlan(plan, base));
    const std::string where = usableRows(plan, base);
    const bool numericTarget = isNumber(find(base, plan.target)->type);
    AdvisorFacts f;
    if (plan.time.empty()) f.otherTime = roles.time;
    if (plan.group.empty() && roles.entity != plan.target) f.otherGroup = roles.entity;

    // 1. The rows, the groups, the times and the classes.
    EDA_ASSIGN_OR_RETURN(
        auto sums, fetch(conn, "SELECT '', (SELECT count(*) FROM " + base.relation + ")::DOUBLE, count(*)::DOUBLE, " +
                                   (plan.group.empty() ? std::string("0::DOUBLE") : "count(DISTINCT " + txt(plan.group) + ")::DOUBLE") + ", " +
                                   (plan.time.empty() ? std::string("0::DOUBLE") : "count(DISTINCT " + timeValue(*find(base, plan.time)) + ")::DOUBLE") +
                                   ", count(DISTINCT " + txt(plan.target) + ")::DOUBLE FROM " + base.relation + " WHERE " + where, exec));
    if (sums.size() != 1 || sums[0].v.size() != 5) return Status{ErrorCode::Internal, "model advisor: expected one row"};
    f.rows = std::uint64_t(sums[0].v[0]);
    f.usable = std::uint64_t(sums[0].v[1]);
    f.groups = std::uint64_t(sums[0].v[2]);
    f.times = std::uint64_t(sums[0].v[3]);
    const auto targets = std::uint64_t(sums[0].v[4]);
    if (f.usable < 30) return bad("only " + rowsText(f.usable) + " can be used (with a target and the chosen time and group); at least 30 are needed");
    if (targets < 2) return bad("the target has only one value in the rows that can be used");
    if (!plan.group.empty() && f.groups < 2) return bad("'" + plan.group + "' has only one group; at least two are needed to test on new groups");
    if (!plan.time.empty() && f.times < 3) return bad("'" + plan.time + "' has fewer than three different times; a test on later rows needs more");
    if (plan.task == ModelTask::Classification) {
        if (targets > kMaxClasses)
            return bad("'" + plan.target + "' has " + count(targets) + " different values; at most " + std::to_string(kMaxClasses) + " classes are supported");
        EDA_ASSIGN_OR_RETURN(auto sizes, fetch(conn, "SELECT '', max(n)::DOUBLE, min(n)::DOUBLE FROM (SELECT count(*) AS n FROM " + base.relation +
                                                         " WHERE " + where + " GROUP BY " + txt(plan.target) + ")", exec));
        f.largestClass = std::uint64_t(sizes.at(0).v.at(0));
        f.smallestClass = std::uint64_t(sizes.at(0).v.at(1));
    }

    // 2. What the columns are, without looking at their values.
    const std::string targetSignal = signal(plan.target);
    for (const auto& c : base.columns) {
        if (c.name == plan.target || c.name == plan.time || c.name == plan.group) continue;
        ModelInput in;
        in.column = c.name;
        in.number = isNumber(c.type);
        const ColumnRole role = roles.of(c.name);
        const auto forbid = [&](const std::string& why) {
            in.allowed = in.proposed = false;
            in.note = why;
        };
        const auto leaveOut = [&](const std::string& why) {
            in.proposed = false;
            in.note = why;
        };
        if (madeFromAllRows(c.name)) forbid("The app computes columns with this name from all rows, also the ones a model is tested on.");
        else if (fittedOnAllRows(c.name, plan))
            forbid(c.name.rfind("cluster", 0) == 0
                       ? "The clusters were found from all rows, also the ones a model is tested on. Find them again with \"Fit on the train split "
                         "only\" (Discover > Clusters) to use them."
                   : c.name.rfind("map_", 0) == 0
                       ? "The map was made from all rows, also the ones a model is tested on. Make it again with \"Fit on the train split only\" "
                         "(Discover > Map) to use it."
                       : "The anomaly scores were fitted on all rows, also the ones a model is tested on. Find them again with \"Fit on the train "
                         "split only\" (Discover > Anomalies) to use them.");
        else if (isTime(c.type)) forbid("A date or time cannot be an input: later rows would always have new values.");
        else if (!in.number && !isCategory(c.type)) forbid("Columns of this type cannot be used.");
        else if (role == ColumnRole::Text) forbid("Free text cannot be used as it is.");
        else if (role == ColumnRole::Id) forbid("It identifies rows, so a model could only learn them by heart (see Project settings > Columns).");
        else if (isFlag(c.name)) leaveOut("It looks like a flag from the data checks. Their limits are computed from all rows.");
        else if ((!targetSignal.empty() && (signal(c.name) == targetSignal || c.name == targetSignal)) || signal(c.name) == plan.target) {
            in.suspicious = true;
            leaveOut("It comes from the same signal as the target.");
        } else if (role == ColumnRole::Group) leaveOut("It names groups: with it, a model only works for the groups it has seen.");
        else if (role == ColumnRole::None) leaveOut("It is marked as not used in Project settings.");
        f.inputs.push_back(std::move(in));
    }

    // 3. Their values in the usable rows (one scan).
    std::string sql = "SELECT ''";
    std::vector<ModelInput*> checked;
    for (auto& in : f.inputs) {
        if (!in.allowed) continue;
        checked.push_back(&in);
        const std::string v = in.number ? numOrNull(in.column) : txt(in.column);
        sql += ", count(" + v + ")::DOUBLE, approx_count_distinct(" + v + ")::DOUBLE, coalesce(min(" + v + ") = max(" + v + "), true)::INTEGER::DOUBLE, " +
               (in.number ? "(max(" + v + ") - min(" + v + "))" : std::string("NULL::DOUBLE")) + ", " +
               (in.number && numericTarget ? "corr(" + v + ", " + numOrNull(plan.target) + ")" : std::string("NULL::DOUBLE"));
    }
    if (checked.empty()) return bad("no column can be used as an input");
    EDA_ASSIGN_OR_RETURN(auto values, fetch(conn, sql + " FROM " + base.relation + " WHERE " + where, exec));
    std::size_t proposed = 0;
    for (std::size_t i = 0; i < checked.size(); ++i) {
        ModelInput& in = *checked[i];
        const double* v = &values.at(0).v.at(5 * i);
        const double filled = v[0];
        in.missingShare = 1 - filled / double(f.usable);
        in.distinct = std::uint64_t(v[1]);
        const std::string& type = find(base, in.column)->type;
        const bool counter = type.find("INT") != std::string::npos && filled >= 100 && v[3] + 1 == filled && double(in.distinct) > 0.9 * filled;
        if (v[2] != 0) {
            in.allowed = in.proposed = false;
            in.note = filled > 0 ? "All its values are the same." : "It has no values.";
        } else if (counter) {
            in.proposed = false;
            in.note = "It counts the rows, so a model could only learn them by heart.";
        } else if (!in.number && in.distinct > 100 && in.note.empty()) {
            in.proposed = false;
            in.note = "It has about " + count(in.distinct) + " different values; a model gets only the most frequent ones.";
        }
        if (!in.allowed) continue;
        in.correlation = v[4];
        if (std::abs(in.correlation) >= 0.98) {
            in.suspicious = true;
            in.proposed = false;
            in.note = "It may give away the target: their correlation is " + fixed(in.correlation, 3) + ". Use it only if it is known before the target is.";
        } else if (plan.task == ModelTask::Classification && in.distinct >= targets && in.distinct <= 1000 && in.distinct * 5 <= f.usable) {
            // Does every value (a missing one counts as a value) belong to one class only?
            const std::string value = in.number ? numOrNull(in.column) : txt(in.column);
            EDA_ASSIGN_OR_RETURN(std::int64_t mixed,
                                 data::queryInt64(conn, "SELECT count(*) FROM (SELECT 1 FROM " + base.relation + " WHERE " + where + " GROUP BY " + value +
                                                            " HAVING count(DISTINCT " + txt(plan.target) + ") > 1)", exec));
            if (mixed == 0) {
                in.suspicious = true;
                in.proposed = false;
                in.note = "It may give away the target: each of its values belongs to one class only. Use it only if it is known before the target is.";
            }
        }
        if (in.proposed && ++proposed > kMaxModelInputs) {
            in.proposed = false;
            in.note = "At most " + std::to_string(kMaxModelInputs) + " inputs can be chosen.";
        }
    }
    return f;
}

std::vector<AuditItem> auditInputs(const AdvisorPlan& plan, const AdvisorFacts& f, const std::vector<std::string>& chosen) {
    std::vector<AuditItem> out;
    const auto add = [&](AuditLevel level, std::string title, std::string detail) { out.push_back({level, std::move(title), std::move(detail)}); };
    const auto isChosen = [&](const ModelInput& i) { return std::find(chosen.begin(), chosen.end(), i.column) != chosen.end(); };

    std::vector<std::string> keys{plan.target};
    if (!plan.time.empty()) keys.push_back(plan.time);
    if (!plan.group.empty()) keys.push_back(plan.group);
    add(AuditLevel::Passed, "Target, time and group are not inputs", quoted(keys) + (keys.size() == 1 ? " is" : " are") + " kept out of the inputs.");
    add(AuditLevel::Passed, "Learned from training rows only",
        "Typical values for missing numbers, scales and categories are learned again in every fold, from its training rows only.");
    if (!f.otherTime.empty())
        add(AuditLevel::Warning, "The order in time is ignored",
            "'" + f.otherTime + "' is a time column, but you confirmed that the order does not matter. If the model will be used on later rows, go back and "
            "choose it; otherwise the scores can look too good.");
    if (!f.otherGroup.empty())
        add(AuditLevel::Warning, "Groups are ignored",
            "'" + f.otherGroup + "' looks like a group column, but you confirmed that groups do not matter. Rows of the same group can be in both the "
            "training rows and the test rows, so the scores say nothing about new groups.");
    std::vector<std::string> computed, left, flags;
    for (const auto& i : f.inputs) {
        if (i.suspicious && isChosen(i)) add(AuditLevel::Warning, "'" + i.column + "' is an input but looks wrong", i.note);
        else if (i.suspicious) left.push_back(i.column);
        else if (isFlag(i.column) && i.allowed && isChosen(i)) add(AuditLevel::Warning, "'" + i.column + "' is an input but looks wrong", i.note);
        if (!i.allowed && (madeFromAllRows(i.column) || fittedOnAllRows(i.column, plan))) computed.push_back(i.column);
    }
    if (!left.empty()) add(AuditLevel::Note, "Left out, because they may give away the target", quoted(left) + ".");
    if (computed.empty()) add(AuditLevel::Passed, "No inputs computed from all rows", "No components, text groups or labels made by the app are inputs.");
    else add(AuditLevel::Note, "Left out, because the app computes them from all rows", quoted(computed) + ".");
    if (f.usable < f.rows)
        add(AuditLevel::Note, rowsText(f.rows - f.usable) + " left out", "They have no target, or no time or group where one is chosen.");
    if (f.usable > kMaxCompareRows)
        add(AuditLevel::Note, "A sample is compared",
            "The models are compared on a fixed sample of " + count(kMaxCompareRows) + " of the " + rowsText(f.usable) + " that can be used.");
    add(AuditLevel::Note, "Please check yourself",
        "The app cannot know when a value is written down. Check that every input is already known when the prediction is needed, also after joins and "
        "cleaning steps that use later or all rows.");
    return out;
}

std::string modelTitle(const std::string& id, ModelTask task) {
    if (id == "baseline") return task == ModelTask::Classification ? "Baseline: always the most frequent class" : "Baseline: always the mean";
    if (id == "linear") return task == ModelTask::Classification ? "Logistic regression" : "Linear model (ridge)";
    if (id == "random_forest") return "Random forest";
    if (id == "gradient_boosting") return "Gradient boosting";
    return id;
}

std::vector<ModelSuggestion> suggestModels(const AdvisorPlan& plan, const AdvisorFacts& f, const std::vector<std::string>& chosen) {
    const bool classes = plan.task == ModelTask::Classification;
    const auto inputs = pick(f, chosen);
    const std::uint64_t n = f.comparedRows();
    const ModelInput *strongest = nullptr, *emptiest = nullptr;
    std::size_t categories = 0, large = 0;
    for (const ModelInput* i : inputs) {
        categories += !i->number;
        large += !i->number && i->distinct > 20;
        if (std::isfinite(i->correlation) && (!strongest || std::abs(i->correlation) > std::abs(strongest->correlation))) strongest = i;
        if (i->missingShare > 0 && (!emptiest || i->missingShare > emptiest->missingShare)) emptiest = i;
    }
    const std::string size = rowsText(n) + " and " + std::to_string(inputs.size()) + (inputs.size() == 1 ? " input" : " inputs") +
                             (categories ? " (" + std::to_string(categories) + (categories == 1 ? " category)" : " categories)") : std::string());
    const double perInput = inputs.empty() ? 0.0 : double(n) / double(inputs.size());
    std::vector<std::string> shared;  // limits of every model except the baseline
    if (classes && f.smallestClass < 10 * std::uint64_t(plan.folds))
        shared.push_back("The smallest class has only " + rowsText(f.smallestClass) + ", so its scores are uncertain.");
    if (large) shared.push_back(std::to_string(large) + (large == 1 ? " category has" : " categories have") +
                                " more than 20 different values; the rare ones are treated as one.");
    const auto withShared = [&](std::vector<std::string> own) {
        own.insert(own.end(), shared.begin(), shared.end());
        return own;
    };

    std::vector<ModelSuggestion> out;
    ModelSuggestion base{"baseline", modelTitle("baseline", plan.task), {}, {"It uses no inputs. A model that is not clearly better has learned nothing useful."}};
    if (classes)
        base.evidence.push_back("The largest class has " + percent(double(f.largestClass) / double(f.usable)) +
                                " of the rows, so this share is right without any model. The models are compared by balanced accuracy, where all classes "
                                "count the same.");
    else base.evidence.push_back("Shows how large the errors are without any model.");
    out.push_back(base);

    ModelSuggestion linear{"linear", modelTitle("linear", plan.task), {"The simplest model, and the easiest to explain: " + size + "."}, {}};
    if (strongest)
        linear.evidence.push_back("The strongest straight-line relation with the target: '" + strongest->column + "', correlation " +
                                  fixed(strongest->correlation, 2) + ".");
    if (perInput < 20) linear.evidence.push_back("With only " + fixed(perInput, 0) + " rows per input, a simple model is less likely to learn noise.");
    if (emptiest)
        linear.evidence.push_back("Missing numbers get the median of the training rows; '" + emptiest->column + "' has the most missing values (" +
                                  percent(emptiest->missingShare) + ").");
    linear.caveats = withShared({"It finds only straight-line effects and no combinations of inputs."});
    out.push_back(linear);

    ModelSuggestion forest{"random_forest", modelTitle("random_forest", plan.task),
                           {"Finds curves and combinations of inputs without tuning: " + size + "."}, {}};
    ModelSuggestion boost{"gradient_boosting", modelTitle("gradient_boosting", plan.task),
                          {"Often the most accurate model for tables with many rows: " + size + "."}, {}};
    std::vector<std::string> trees;
    if (!classes)
        trees.push_back(std::string("It cannot predict values beyond those in the training rows") +
                        (plan.time.empty() ? "." : ", for example when the target keeps rising over time."));
    forest.caveats = withShared(trees);
    forest.caveats.insert(forest.caveats.begin(), "It is harder to explain than a linear model.");
    if (n < 1000) trees.insert(trees.begin(), "With fewer than 1,000 rows it easily learns noise; compare its training and test scores.");
    boost.caveats = withShared(trees);
    boost.caveats.insert(boost.caveats.begin(), "It is harder to explain than a linear model.");
    out.push_back(forest);
    out.push_back(boost);
    return out;
}

Result<std::vector<CompareInput>> compareInputs(const AdvisorPlan& plan, const data::DatasetInfo& base, const AdvisorFacts& facts,
                                                const std::vector<std::string>& chosen) {
    EDA_RETURN_IF_ERROR(checkPlan(plan, base));
    if (chosen.empty()) return bad("choose at least one input");
    if (chosen.size() > kMaxModelInputs) return bad("choose at most " + std::to_string(kMaxModelInputs) + " inputs");
    std::vector<CompareInput> out;
    std::set<std::string> seen;
    for (const auto& name : chosen) {
        if (!seen.insert(name).second) return bad("'" + name + "' is chosen twice");
        const auto it = std::find_if(facts.inputs.begin(), facts.inputs.end(), [&](const ModelInput& i) { return i.column == name; });
        if (it == facts.inputs.end() || !find(base, name)) return bad("'" + name + "' cannot be an input");
        if (!it->allowed || name == plan.target || name == plan.time || name == plan.group || madeFromAllRows(name) || fittedOnAllRows(name, plan))
            return bad("'" + name + "' cannot be an input. " + it->note);
        out.push_back({name, it->number});
    }
    return out;
}

std::string compareCopySql(const AdvisorPlan& plan, const data::DatasetInfo& base, const std::vector<CompareInput>& inputs,
                           const std::filesystem::path& parquet) {
    std::string columns = (plan.task == ModelTask::Regression ? num(plan.target) : txt(plan.target)) + " AS y";
    if (!plan.time.empty()) columns += ", epoch_us(" + timeValue(*find(base, plan.time)) + ") AS t";
    if (!plan.group.empty()) columns += ", " + txt(plan.group) + " AS g";
    for (std::size_t i = 0; i < inputs.size(); ++i)
        columns += ", " + (inputs[i].number ? numOrNull(inputs[i].column) : txt(inputs[i].column)) + " AS f" + std::to_string(i);
    // The sample depends only on the position of a row, so it is the same every time.
    return "COPY (SELECT * EXCLUDE (__n) FROM (SELECT " + columns + ", __n FROM (SELECT *, row_number() OVER () AS __n FROM " + base.relation +
           ") WHERE " + usableRows(plan, base) + " ORDER BY hash(__n), __n LIMIT " + std::to_string(kMaxCompareRows) + ") ORDER BY __n) TO " +
           data::sqlPath(parquet) + " (FORMAT parquet)";
}

double mean(const std::vector<double>& v) { return v.empty() ? 0.0 : std::accumulate(v.begin(), v.end(), 0.0) / double(v.size()); }

double standardDeviation(const std::vector<double>& v) {
    if (v.size() < 2) return 0.0;
    const double m = mean(v);
    double sum = 0;
    for (double x : v) sum += (x - m) * (x - m);
    return std::sqrt(sum / double(v.size() - 1));
}

Recommendation recommend(const ModelComparison& c) {
    if (c.models.empty() || c.folds.empty()) return {};
    const double sign = c.higherIsBetter ? 1 : -1;
    const ComparedModel* best = &c.models.front();
    for (const auto& m : c.models) {
        if (sign * mean(m.test) > sign * mean(best->test)) best = &m;
    }
    const double margin = standardDeviation(best->test) / std::sqrt(double(best->test.size()));
    const ComparedModel* simplest = best;
    for (const auto& m : c.models) {  // from simple to complex
        if (sign * mean(m.test) >= sign * mean(best->test) - margin) {
            simplest = &m;
            break;
        }
    }
    const ComparedModel& baseline = c.models.front();
    const std::string name = c.metric == "mae" ? "mean absolute error" : "balanced accuracy";
    const auto score = [&](const ComparedModel& m) { return number(mean(m.test)); };
    const std::string folds = std::to_string(c.folds.size());
    Recommendation r{simplest->id, {}};
    if (simplest == &baseline) {
        r.text = "No model is clearly better than the baseline (" + name + " " + score(baseline) + "; the best model has " + score(*best) +
                 "). With these inputs the target cannot be predicted reliably.";
        if (best == &baseline)
            r.text = "No model is better than the baseline (" + name + " " + score(baseline) + "). With these inputs the target cannot be predicted reliably.";
        return r;
    }
    std::size_t wins = 0;
    for (std::size_t i = 0; i < simplest->test.size() && i < baseline.test.size(); ++i) wins += sign * simplest->test[i] > sign * baseline.test[i];
    r.text = modelTitle(simplest->id, c.task) + ": " + name + " " + score(*simplest) + " on average in " + folds + " folds (baseline " + score(baseline) +
             "), better than the baseline in " + std::to_string(wins) + " of " + folds + " folds.";
    if (simplest != best)
        r.text += " " + modelTitle(best->id, c.task) + " has " + score(*best) + ", but the difference is within one standard error, so the simpler model is suggested.";
    r.text += " The folds were also used to choose this model, so check it on new rows before you rely on it.";
    return r;
}

std::vector<AuditItem> auditComparison(const ModelComparison& c) {
    std::vector<AuditItem> out;
    std::uint64_t tested = 0, shared = 0, repeated = 0, unseen = 0, early = 0, sharedGroups = 0;
    for (const auto& f : c.folds) {
        tested += f.testRows;
        shared += f.sharedRows;
        repeated += f.repeatedRows;
        unseen += f.unseenClassRows;
        early += f.trainRowsNotBeforeTest;
        sharedGroups += f.sharedGroups;
    }
    const std::string folds = std::to_string(c.folds.size());
    const auto check = [&](std::uint64_t wrong, const std::string& title, const std::string& detail) {
        out.push_back({wrong ? AuditLevel::Warning : AuditLevel::Passed, title, detail + " Found: " + count(wrong) + "."});
    };
    check(shared, "Training and test rows are separate", "Rows that are in both, in " + folds + " folds.");
    if (c.validation == ModelValidation::Chronological || c.validation == ModelValidation::ChronologicalGroup)
        check(early, "Training rows come before the test rows", "Training rows at or after the first test time, in " + folds + " folds.");
    if (c.validation == ModelValidation::Group || c.validation == ModelValidation::ChronologicalGroup)
        check(sharedGroups, "Every test group is new", "Groups that are in both, in " + folds + " folds.");
    if (tested) {
        const double share = double(repeated) / double(tested);
        out.push_back({share > 0.01 ? AuditLevel::Warning : AuditLevel::Passed, "Repeated rows",
                       rowsText(repeated) + " of the " + count(tested) + " tested (" + percent(share) +
                           ") have the same target and inputs as a training row." +
                           (share > 0.01 ? " If they are copies, remove them; otherwise the scores can look too good." : "")});
    }
    const double limit = c.task == ModelTask::Classification ? 0.98 : 0.95;
    const std::string metric = c.task == ModelTask::Classification ? "balanced accuracy" : "R²";
    bool alone = false;
    const std::pair<std::string, double>* top = nullptr;
    for (const auto& input : c.alone) {
        if (!top || input.second > top->second) top = &input;
        if (input.second < limit) continue;
        alone = true;
        out.push_back({AuditLevel::Warning, "'" + input.first + "' alone predicts the target almost perfectly",
                       "A small tree on this input alone reaches " + metric + " " + fixed(input.second, 3) +
                           ". Check that it is known before the target is; otherwise leave it out and compare again."});
    }
    if (!alone && top)
        out.push_back({AuditLevel::Passed, "No input gives away the target on its own",
                       "The best single input is '" + top->first + "' (" + metric + " " + fixed(top->second, 3) + "; the limit is " + fixed(limit, 2) + ")."});
    if (unseen)
        out.push_back({AuditLevel::Warning, "Classes that were not in the training rows",
                       rowsText(unseen) + " of the " + count(tested) + " tested belong to a class that the model could not know."});
    if (!c.skipped.empty()) {
        std::string text;
        for (const auto& s : c.skipped) text += (text.empty() ? "" : "; ") + s;
        out.push_back({AuditLevel::Warning, "Some folds could not be tested", text + "."});
    }
    return out;
}

}  // namespace eda::analytics
