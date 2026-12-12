#include "analytics/Pipeline.h"

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <set>

namespace eda::analytics::pipeline {

namespace {

std::string fmt(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.3g", v);
    return b;
}
std::string pct(double share) { return fmt(100 * share) + " %"; }

// Findings of the audit by check, for the inputs.
struct AuditIndex {
    std::map<std::string, std::vector<const audit::Finding*>> byCheck;
    const std::vector<const audit::Finding*>& of(const std::string& check) const {
        static const std::vector<const audit::Finding*> none;
        const auto it = byCheck.find(check);
        return it == byCheck.end() ? none : it->second;
    }
    // the finding of `check` about `column` (its first column)
    const audit::Finding* about(const std::string& check, const std::string& column) const {
        for (const auto* f : of(check))
            if (!f->columns.empty() && f->columns.front() == column) return f;
        return nullptr;
    }
    bool mentions(const std::string& check, const std::string& column) const {
        for (const auto* f : of(check))
            if (std::find(f->columns.begin(), f->columns.end(), column) != f->columns.end()) return true;
        return false;
    }
};

std::string jsonText(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') o += '\\', o += char(c);
        else if (c == '\n') o += "\\n";
        else if (c == '\r') o += "\\r";
        else if (c == '\t') o += "\\t";
        else if (c < 0x20) {
            char b[8];
            std::snprintf(b, sizeof b, "\\u%04x", c);
            o += b;
        } else o += char(c);
    }
    return o + "\"";
}
std::string jsonList(const std::vector<std::string>& v) {
    std::string o = "[";
    for (std::size_t i = 0; i < v.size(); ++i) o += (i ? "," : "") + jsonText(v[i]);
    return o + "]";
}
std::string jsonMap(const std::map<std::string, std::string>& m) {
    std::string o = "{";
    bool first = true;
    for (const auto& [k, v] : m) o += (first ? "" : ",") + jsonText(k) + ":" + jsonText(v), first = false;
    return o + "}";
}

}  // namespace

const char* toString(Budget b) { return b == Budget::Thorough ? "thorough" : "quick"; }

eda::Result<Card> build(const Request& rq) {
    for (Confirmation c : kConfirmations)
        if (!rq.plan.confirmed.count(c)) return Status{ErrorCode::InvalidArgument, std::string("confirm the ") + toString(c) + " first (model advisor)"};
    Card card;
    card.plan = rq.plan;
    card.budget = rq.budget;
    const bool thorough = rq.budget == Budget::Thorough;
    const bool classification = rq.plan.task == ModelTask::Classification;
    AuditIndex idx;
    if (rq.audit)
        for (const auto& f : rq.audit->findings) idx.byCheck[f.check].push_back(&f);
    else
        card.warnings.push_back("No data audit yet: run Overview → Run full audit so the pipeline can answer its findings (leaks, redundant columns, outliers).");

    // ---- cleaning: the audit actions the user accepted, in the audit's order
    if (rq.audit)
        for (const auto& f : rq.audit->findings) {
            if (std::find(rq.acceptedFindings.begin(), rq.acceptedFindings.end(), f.id) == rq.acceptedFindings.end() || f.action.op == "investigate") continue;
            Step s{"cleaning", "apply_finding", f.columns, f.action.params, "Accepted from the audit: " + f.title + ".", {f.id}};
            s.params["op"] = f.action.op;
            card.steps.push_back(std::move(s));
        }

    // ---- which inputs go in
    std::vector<const ModelInput*> inputs;
    for (const auto& in : rq.facts.inputs)
        if (std::find(rq.chosen.begin(), rq.chosen.end(), in.column) != rq.chosen.end()) inputs.push_back(&in);
    const auto drop = [&](const std::string& col, const std::string& reason, std::vector<std::string> findings) {
        if (std::find(card.dropped.begin(), card.dropped.end(), col) != card.dropped.end()) return;
        card.dropped.push_back(col);
        card.steps.push_back(Step{"selection", "drop", {col}, {}, reason, std::move(findings)});
    };
    for (const auto* in : inputs) {
        const std::string& c = in->column;
        if (!in->allowed) drop(c, "Cannot be an input: " + in->note, {});
        else if (const auto* f = idx.about("leakage_suspects", c)) drop(c, "Gives the target away (" + f->title + "): it would make every score too good.", {f->id});
        else if (const auto* f2 = idx.about("constant_columns", c)) drop(c, "Constant or nearly so: it carries no information.", {f2->id});
        else if (const auto* f3 = idx.about("redundant_pairs", c)) drop(c, f3->evidence.text, {f3->id});
        else if (const auto* f4 = idx.about("derivable_columns", c)) {
            if (f4->severity != "info") drop(c, f4->title + ": keep only the original.", {f4->id});
        } else if (const auto* f5 = idx.about("id_like_columns", c)) drop(c, "An identifier: a model would learn the rows by heart.", {f5->id});
    }
    std::vector<const ModelInput*> kept;
    for (const auto* in : inputs)
        if (std::find(card.dropped.begin(), card.dropped.end(), in->column) == card.dropped.end()) kept.push_back(in), card.inputs.push_back(in->column);
    const auto isText = [&](const std::string& c) { return std::find(rq.textColumns.begin(), rq.textColumns.end(), c) != rq.textColumns.end(); };
    const auto isTime = [&](const std::string& c) { return std::find(rq.timeColumns.begin(), rq.timeColumns.end(), c) != rq.timeColumns.end(); };

    // ---- imputation per column
    for (const auto* in : kept) {
        if (in->missingShare <= 0 || isText(in->column)) continue;
        const std::string& c = in->column;
        const audit::Finding* mnar = idx.about("missing_not_at_random", c);
        std::vector<std::string> ids;
        if (const auto* f = idx.about("missing_per_column", c)) ids.push_back(f->id);
        if (mnar) ids.push_back(mnar->id);
        if (!rq.plan.time.empty() && !rq.plan.group.empty() && in->number && !isTime(c)) {
            card.steps.push_back(Step{"imputation", "ffill_in_group", {c}, {{"group", rq.plan.group}, {"time", rq.plan.time}},
                                      "Missing in " + pct(in->missingShare) + " of rows: carried forward from the same group's last value (past only, never across the split), then the median.",
                                      ids});
        } else if (in->number) {
            card.steps.push_back(Step{"imputation", "median", {c}, {}, "Missing in " + pct(in->missingShare) + " of rows: the median of the training rows (fitted inside each fold).", ids});
        } else {
            const bool constant = in->missingShare >= 0.05;
            card.steps.push_back(Step{"imputation", constant ? "constant" : "most_frequent", {c}, constant ? std::map<std::string, std::string>{{"fill_value", "(missing)"}} : std::map<std::string, std::string>{},
                                      constant ? "Missing in " + pct(in->missingShare) + " of rows: kept as its own category \"(missing)\"."
                                               : "Missing in " + pct(in->missingShare) + " of rows: the most frequent category of the training rows.",
                                      ids});
        }
        if (mnar || in->missingShare >= 0.01)
            card.steps.push_back(Step{"imputation", "missing_indicator", {c}, {},
                                      mnar ? "Whether the value is missing tells something (" + mnar->title + "): a 0/1 column keeps it." : "A 0/1 column says where the value was filled in.",
                                      ids});
    }

    // ---- encoding
    for (const auto* in : kept) {
        if (in->number || isText(in->column) || isTime(in->column)) continue;
        const std::string& c = in->column;
        std::vector<std::string> ids;
        if (const auto* f = idx.about("high_cardinality", c)) ids.push_back(f->id);
        if (const auto* f = idx.about("rare_category_share", c)) ids.push_back(f->id);
        if (in->distinct <= kOneHotMaxLevels) {
            card.steps.push_back(Step{"encoding", "one_hot", {c}, {{"handle_unknown", "ignore"}},
                                      std::to_string(in->distinct) + " categories: one 0/1 column each (unknown categories at prediction time are all 0).", ids});
        } else if (rq.plan.task == ModelTask::Regression || classification) {
            card.steps.push_back(Step{"encoding", "target_encoding_cv", {c}, {{"cv", "5"}, {"smooth", "auto"}},
                                      std::to_string(in->distinct) + " categories: each replaced by the mean target of its category, computed inside the training folds only (cross-fitted), so the test rows never see their own target.",
                                      ids});
            card.steps.push_back(Step{"encoding", "frequency", {c}, {}, "Also its share of the rows, which needs no target.", ids});
        }
    }

    // ---- features
    for (const auto* in : kept)
        if (isTime(in->column))
            card.steps.push_back(Step{"features", "date_parts", {in->column}, {{"parts", "year,month,weekday,hour"}}, "Year, month, weekday and hour as numbers; the raw time stamp is not an input.", {}});
    if (!rq.plan.time.empty()) {
        std::vector<std::string> measures;
        for (const auto* in : kept)
            if (in->number && !isTime(in->column)) measures.push_back(in->column);
        if (!measures.empty()) {
            std::string lags = "1,2,3";
            std::vector<std::string> ids;
            for (const auto* f : idx.of("lagged_target")) ids.push_back(f->id);
            for (const auto* f : idx.of("seasonality")) ids.push_back(f->id);
            std::map<std::string, std::string> p{{"lags", lags}, {"time", rq.plan.time}};
            if (!rq.plan.group.empty()) p["group"] = rq.plan.group;
            card.steps.push_back(Step{"features", "lags", measures, p,
                                      "Past values of each measure (1, 2 and 3 rows back" + std::string(rq.plan.group.empty() ? "" : ", within the group") +
                                          "), so the model sees the recent history; never future rows.",
                                      ids});
            p.erase("lags");
            p["windows"] = "3,12";
            card.steps.push_back(Step{"features", "rolling_mean", measures, p, "Mean of the last 3 and 12 rows (past only) of each measure.", ids});
        }
    }
    for (const auto* in : kept)
        if (isText(in->column)) {
            if (rq.libraries.minilm)
                card.steps.push_back(Step{"features", "minilm", {in->column}, {{"model", "all-MiniLM-L6-v2"}}, "Text as a 384-number meaning vector (MiniLM of the AI pack).", {}});
            else
                card.steps.push_back(Step{"features", "tfidf", {in->column}, {{"max_features", thorough ? "20000" : "5000"}, {"ngram", "1,2"}},
                                          "Text as word and word-pair weights (TF-IDF).", {}});
        }
    for (const auto& [num, den] : rq.ratios)
        card.steps.push_back(Step{"features", "ratio", {num, den}, {}, num + " ÷ " + den + ", as asked (missing where " + den + " is 0).", {}});

    // ---- scaling (linear models only)
    {
        std::vector<std::string> robust, standard;
        for (const auto* in : kept)
            if (in->number && !isTime(in->column) && !isText(in->column))
                (idx.mentions("outliers", in->column) || idx.mentions("heavy_tails", in->column) ? robust : standard).push_back(in->column);
        if (!standard.empty()) {
            Step s{"scaling", "standard_scaler", standard, {}, "Mean 0 and standard deviation 1, for the linear model only (trees do not need it).", {}};
            s.linearOnly = true;
            card.steps.push_back(s);
        }
        if (!robust.empty()) {
            std::vector<std::string> ids;
            for (const auto& c : robust) {
                if (const auto* f = idx.about("outliers", c)) ids.push_back(f->id);
                if (const auto* f = idx.about("heavy_tails", c)) ids.push_back(f->id);
            }
            Step s{"scaling", "robust_scaler", robust, {}, "Median and quartiles instead of mean and standard deviation, because these columns have outliers or heavy tails (linear model only).", ids};
            s.linearOnly = true;
            card.steps.push_back(s);
        }
    }

    // ---- selection: mutual information top-k when there are many inputs
    if (kept.size() > 30 || (thorough && kept.size() > 10)) {
        const std::size_t k = std::min<std::size_t>(kept.size(), thorough ? 30 : 20);
        std::vector<std::string> ids;
        for (const auto* f : idx.of("target_information")) ids.push_back(f->id);
        card.steps.push_back(Step{"selection", "mutual_information_top_k", {}, {{"k", std::to_string(k)}},
                                  "Keep the " + std::to_string(k) + " inputs with the most mutual information with the target (chosen inside each fold).", ids});
    }

    // ---- validation (from the plan; never weakened)
    Validation& v = card.validation;
    v.kind = validationFor(rq.plan);
    v.folds = thorough ? std::max(rq.plan.folds, 5) : std::min(rq.plan.folds, 3);
    switch (v.kind) {
    case ModelValidation::Random:
        v.splitter = classification ? "StratifiedKFold" : "KFold";
        v.holdout = classification ? "a stratified 20 % of the rows, chosen with the seed before anything is fitted" : "a random 20 % of the rows, chosen with the seed before anything is fitted";
        v.reason = "The rows have no order and no groups that matter (confirmed).";
        break;
    case ModelValidation::Chronological:
        v.splitter = "TimeSeriesSplit";
        v.gap = std::max<std::uint64_t>(1, rq.facts.usable / 200);
        v.holdout = "the latest 20 % of the rows in time";
        v.reason = "Time matters (confirmed): always trained on earlier rows and tested on later ones, with a gap of " + std::to_string(v.gap) + " rows so lags cannot leak.";
        break;
    case ModelValidation::Group:
        v.splitter = "GroupKFold";
        v.holdout = "20 % of the groups of " + rq.plan.group + ", never seen in training";
        v.reason = "New groups of " + rq.plan.group + " must be predicted (confirmed): every group is either in training or in test.";
        break;
    case ModelValidation::ChronologicalGroup:
        v.splitter = "GroupTimeSeriesSplit";
        v.gap = std::max<std::uint64_t>(1, rq.facts.usable / 200);
        v.holdout = "the latest 20 % in time, of groups not used for training";
        v.reason = "Both time and groups matter (confirmed): later rows of other groups.";
        break;
    }

    // ---- metrics
    const bool imbalanced = classification && rq.facts.smallestClass > 0 && (double(rq.facts.largestClass) / double(rq.facts.smallestClass) >= 3 || !idx.of("class_imbalance").empty());
    if (classification) {
        if (imbalanced) {
            card.metrics = {"average_precision", "f1_macro", "balanced_accuracy"};
            card.warnings.push_back("The classes are imbalanced (" + std::to_string(rq.facts.largestClass) + " against " + std::to_string(rq.facts.smallestClass) +
                                    " rows): judged by precision-recall and F1, not accuracy.");
        } else {
            card.metrics = {"balanced_accuracy", "f1_macro", "roc_auc"};
        }
    } else {
        card.metrics = {"mae", "rmse", "mape_safe"};  // MAPE over rows whose target is not near 0
    }

    // ---- models
    const auto add = [&](const std::string& id, const std::string& title, bool available, const std::string& reason) { card.candidates.push_back({id, title, available, reason}); };
    add("dummy", classification ? "Baseline: the most frequent class" : "Baseline: the mean", true, "Any model must beat this to be worth anything.");
    if (!rq.plan.time.empty()) add("seasonal_naive", "Baseline: the last value (seasonal naive)", true, "For data in time: tomorrow like today is hard to beat.");
    add("linear", classification ? "Logistic regression (regularised)" : "Ridge regression", true, "Simple and stable; shows whether straight-line effects are enough.");
    const bool small = rq.facts.usable < kSmallRows;
    add("random_forest", "Random forest", true, "Handles curves and interactions with little tuning.");
    if (!small) {
        add("extra_trees", "Extra trees", true, "Like the forest, more random; often as good and faster.");
        add("hist_gradient_boosting", "Histogram gradient boosting", true, "Usually the strongest on tables; handles missing values itself.");
        add("lightgbm", "LightGBM", rq.libraries.lightgbm, rq.libraries.lightgbm ? "Fast gradient boosting." : "Not installed in the worker environment: skipped.");
        add("xgboost", "XGBoost", rq.libraries.xgboost, rq.libraries.xgboost ? "Gradient boosting with strong regularisation." : "Not installed in the worker environment: skipped.");
        add("catboost", "CatBoost", rq.libraries.catboost, rq.libraries.catboost ? "Gradient boosting with built-in category handling." : "Not installed in the worker environment: skipped.");
    } else {
        card.warnings.push_back("Only " + std::to_string(rq.facts.usable) + " usable rows: simple models only (linear and random forest), and scores will vary a lot between folds.");
    }
    if (!idx.of("multicollinearity").empty()) card.warnings.push_back("Some inputs are explained by others (audit): the linear model's coefficients are unstable; trust its score, not its weights.");
    if (!idx.of("target_drift").empty()) card.warnings.push_back("The target changes over time or groups (audit): the holdout score is the one to trust.");

    // ---- tuning and explainability
    card.tuningTrials = thorough ? 20 : 0;
    if (thorough) {
        card.steps.push_back(Step{"tuning", rq.libraries.optuna ? "optuna" : "grid", {}, {{"trials", "20"}},
                                  rq.libraries.optuna ? "20 Optuna trials per model, scored inside the training folds only (never on the holdout)."
                                                      : "Optuna is not installed: a small grid per model, inside the training folds only.",
                                  {}});
    }
    card.steps.push_back(Step{"explainability", "permutation_importance", {}, {{"repeats", thorough ? "10" : "5"}}, "How much the holdout score drops when one input is shuffled.", {}});
    if (rq.libraries.shap) card.steps.push_back(Step{"explainability", "shap", {}, {}, "Contribution of each input to each prediction, for tree models.", {}});

    // ---- budgets (low-spec: 1.5 GB worker, 5 minutes)
    card.rowLimit = thorough ? kMaxCompareRows : std::min<std::uint64_t>(kMaxCompareRows, 20000);
    card.memoryMb = 1536;
    card.timeLimitS = thorough ? 900 : 300;
    if (rq.facts.usable > card.rowLimit)
        card.warnings.push_back("A fixed sample of " + std::to_string(card.rowLimit) + " of " + std::to_string(rq.facts.usable) + " rows is used (seed " + std::to_string(card.seed) + ").");
    return card;
}

std::vector<DataInput> dataInputs(const Card& card, const Request& rq) {
    std::vector<DataInput> out;
    for (const auto& name : card.inputs) {
        const auto it = std::find_if(rq.facts.inputs.begin(), rq.facts.inputs.end(), [&](const ModelInput& in) { return in.column == name; });
        if (it == rq.facts.inputs.end()) continue;
        const bool text = std::find(rq.textColumns.begin(), rq.textColumns.end(), name) != rq.textColumns.end();
        const bool time = std::find(rq.timeColumns.begin(), rq.timeColumns.end(), name) != rq.timeColumns.end();
        out.push_back({name, text ? "text" : time ? "time" : it->number ? "number" : "category"});
    }
    return out;
}

std::string copySql(const Card& card, const data::DatasetInfo& base, const std::vector<DataInput>& inputs, const std::filesystem::path& parquet) {
    const auto q = [](const std::string& c) { return data::quoteIdentifier(c); };
    const auto num = [&](const std::string& c) {
        return "CASE WHEN isfinite(TRY_CAST(" + q(c) + " AS DOUBLE)) THEN TRY_CAST(" + q(c) + " AS DOUBLE) END";
    };
    const auto txt = [&](const std::string& c) { return "CAST(" + q(c) + " AS VARCHAR)"; };
    const auto us = [&](const std::string& c) { return "epoch_us(CAST(" + q(c) + " AS TIMESTAMP))"; };
    const auto& plan = card.plan;
    std::string cols = (plan.task == ModelTask::Regression ? num(plan.target) : txt(plan.target)) + " AS y";
    std::string where = q(plan.target) + " IS NOT NULL";
    if (plan.task == ModelTask::Regression) where = num(plan.target) + " IS NOT NULL";
    if (!plan.time.empty()) cols += ", " + us(plan.time) + " AS t", where += " AND " + q(plan.time) + " IS NOT NULL";
    if (!plan.group.empty()) cols += ", " + txt(plan.group) + " AS g", where += " AND " + q(plan.group) + " IS NOT NULL";
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        const auto& in = inputs[i];
        const std::string e = in.type == "number" ? num(in.column) : in.type == "time" ? "CAST(" + us(in.column) + " AS DOUBLE)" : txt(in.column);
        cols += ", " + e + " AS f" + std::to_string(i);
    }
    // the same sample every time: it depends only on the position of a row
    return "COPY (SELECT * EXCLUDE (__n) FROM (SELECT " + cols + ", __n FROM (SELECT *, row_number() OVER () AS __n FROM " + base.relation + ") WHERE " +
           where + " ORDER BY hash(__n), __n LIMIT " + std::to_string(card.rowLimit) + ") ORDER BY __n) TO " + data::sqlPath(parquet) + " (FORMAT parquet)";
}

std::string toJson(const Card& c) {
    std::string o = "{\"schema_version\":" + std::to_string(c.schemaVersion);
    o += ",\"target\":" + jsonText(c.plan.target) + ",\"task\":" + jsonText(toString(c.plan.task)) + ",\"time\":" + jsonText(c.plan.time) + ",\"group\":" + jsonText(c.plan.group);
    o += ",\"budget\":" + jsonText(toString(c.budget)) + ",\"inputs\":" + jsonList(c.inputs) + ",\"dropped\":" + jsonList(c.dropped);
    o += ",\"steps\":[";
    for (std::size_t i = 0; i < c.steps.size(); ++i) {
        const auto& s = c.steps[i];
        o += std::string(i ? "," : "") + "{\"stage\":" + jsonText(s.stage) + ",\"kind\":" + jsonText(s.kind) + ",\"columns\":" + jsonList(s.columns) +
             ",\"params\":" + jsonMap(s.params) + ",\"reason\":" + jsonText(s.reason) + ",\"findings\":" + jsonList(s.findings) +
             ",\"linear_only\":" + (s.linearOnly ? "true" : "false") + "}";
    }
    o += "],\"candidates\":[";
    for (std::size_t i = 0; i < c.candidates.size(); ++i) {
        const auto& m = c.candidates[i];
        o += std::string(i ? "," : "") + "{\"id\":" + jsonText(m.id) + ",\"title\":" + jsonText(m.title) + ",\"available\":" + (m.available ? "true" : "false") +
             ",\"reason\":" + jsonText(m.reason) + "}";
    }
    const auto& v = c.validation;
    o += "],\"validation\":{\"kind\":" + jsonText(toString(v.kind)) + ",\"splitter\":" + jsonText(v.splitter) + ",\"folds\":" + std::to_string(v.folds) +
         ",\"gap\":" + std::to_string(v.gap) + ",\"holdout_share\":" + fmt(v.holdoutShare) + ",\"holdout\":" + jsonText(v.holdout) + ",\"reason\":" + jsonText(v.reason) + "}";
    o += ",\"metrics\":" + jsonList(c.metrics) + ",\"warnings\":" + jsonList(c.warnings);
    o += ",\"row_limit\":" + std::to_string(c.rowLimit) + ",\"memory_mb\":" + std::to_string(c.memoryMb) + ",\"time_limit_s\":" + std::to_string(c.timeLimitS) +
         ",\"tuning_trials\":" + std::to_string(c.tuningTrials) + ",\"seed\":" + std::to_string(c.seed) + "}";
    return o;
}

}  // namespace eda::analytics::pipeline
