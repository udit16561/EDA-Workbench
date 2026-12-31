#include "project/Recipe.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>

#include <algorithm>
#include <cctype>
#include <map>
#include <set>

#include "project/JsonIo.h"
#include "project/ProjectFormat.h"

namespace eda::project {
namespace fs = std::filesystem;
using namespace detail;

namespace {

// The op registry. Phase 1 has the import steps only; later phases add their ops here,
// each with an engine version and a typed parameter list.
// import.xlsx = import.csv (the sheet is converted to CSV first) + the sheet name.
std::vector<OpSpec> withXlsx(std::vector<OpSpec> ops) {
    for (const auto& op : ops) {
        if (op.name != "import.csv") continue;
        OpSpec x = op;
        x.name = "import.xlsx";
        x.params.push_back({"sheet", QJsonValue::String, true});
        ops.push_back(x);
        break;
    }
    return ops;
}

const std::vector<OpSpec>& registry() {
    static const std::vector<OpSpec> ops = withXlsx({
        {"import.csv", 1,
         {{"delimiter", QJsonValue::String, true},
          {"header", QJsonValue::Bool, true},
          {"encoding", QJsonValue::String, false},
          {"decimal", QJsonValue::String, false},
          {"timestamp_format", QJsonValue::String, false},
          {"skip_rows", QJsonValue::Double, false},
          // import wizard (Phase 1): the reviewed dialect and column plan, so a replay reads the
          // file exactly as it was imported (project/Sources.h csvImportParams)
          {"quote", QJsonValue::String, false},
          {"thousands", QJsonValue::String, false},
          {"null_values", QJsonValue::Array, false},
          {"columns", QJsonValue::Array, false},
          {"multiline", QJsonValue::Bool, false},   // quoted line breaks: serial scan
          {"name", QJsonValue::String, false},      // dataset display name
          {"storage", QJsonValue::String, false}},  // "imported" (table) or "linked" (view)
         1, 1, true},
        // a Parquet file as it is (drag and drop, File > Import, the samples, the generator)
        {"import.parquet", 1,
         {{"name", QJsonValue::String, false},
          {"storage", QJsonValue::String, false}},
         1, 1, true},
        // v1.0: several same-schema files as one dataset (data/import/MultiFile.h), inputs in file order
        {"import.union", 1,
         {{"name", QJsonValue::String, true},
          {"source_column", QJsonValue::String, true}},
         1, 100000, true},
        // JSON, a table of a database file, or text documents (data/import/SourceTables.h), inputs in file order
        {"import.source", 1,
         {{"name", QJsonValue::String, true},
          {"kind", QJsonValue::String, true},          // json | database | documents | log | word_table
          {"schema", QJsonValue::String, false},       // database
          {"table", QJsonValue::String, false},        // database; word_table: its number (1, 2, ...)
          {"flatten", QJsonValue::Bool, false},        // json: nested fields become columns
          {"explode", QJsonValue::String, false},      // json: a list column whose items become the rows (v1.2 U5)
          {"paragraphs", QJsonValue::Bool, false},     // documents: one row per paragraph
          {"chunks", QJsonValue::Bool, false}},        // documents: one row per chunk with page and section (v1.2 U6)
         1, 100000, true},
        // Phase S: a suggestion applied (a new dataset version) or dismissed (remembered, no data change)
        {"suggestion.apply", 1,
         {{"suggestion_id", QJsonValue::String, true},
          {"kind", QJsonValue::String, true},
          {"action", QJsonValue::String, true},   // flag_rows | set_null_where | dedupe_keys | drop_duplicates | drop_column
          {"column", QJsonValue::String, false},
          {"predicate", QJsonValue::String, true},
          {"flag_column", QJsonValue::String, false},
          {"name", QJsonValue::String, false}},
         1, 1, false},
        {"suggestion.dismiss", 1,
         {{"suggestion_id", QJsonValue::String, true}, {"kind", QJsonValue::String, true}, {"title", QJsonValue::String, false}},
         1, 1, false},
        // Phase V annotation: mark a time range with a label -> a new flag column (contract only;
        // the executor arrives with the annotation tool).
        {"flag.time_range", 1,
         {{"time_column", QJsonValue::String, true},
          {"start", QJsonValue::String, true},
          {"end", QJsonValue::String, true},
          {"label", QJsonValue::String, true},
          {"flag_column", QJsonValue::String, true}},
         1, 1, false},
        // v1.5 Z1b: a fixed-size random sample of the rows ("Make it smaller", data/transform/Sample.h)
        {"rows.sample", 1,
         {{"rows", QJsonValue::Double, true},
          {"seed", QJsonValue::Double, true},
          {"name", QJsonValue::String, false}},
         1, 1, false},
        // Phase U: fixed windows over a time series, one row per window (data/transform/Windows.h).
        {"window.fixed", 1,
         {{"entity", QJsonValue::String, false},
          {"time", QJsonValue::String, true},
          {"signals", QJsonValue::Array, true},
          {"length", QJsonValue::Double, true},
          {"stride", QJsonValue::Double, true},
          {"name", QJsonValue::String, false}},
         1, 1, false},
        // v1.0 item 4: texts grouped by the label worker (data/transform/TextGroups.h); `model`
        // and `seed` make the worker output reproducible.
        {"text.groups", 1,
         {{"column", QJsonValue::String, true},
          {"model", QJsonValue::String, true},
          {"seed", QJsonValue::Double, true},
          {"outlier_score", QJsonValue::String, false},  // "exact"; absent = approximate from 4096 texts (QUESTIONS #69)
          {"cluster_method", QJsonValue::String, false}, // "dbscan"; absent = HDBSCAN (v1.4 S3)
          {"name", QJsonValue::String, false}},
         1, 1, false},
        // v1.2e: labels checked by the label worker (data/transform/LabelIssues.h): label_issue,
        // label_quality, label_suggested. `group` (optional) holds whole groups out of a fold together.
        {"label.issues", 1,
         {{"column", QJsonValue::String, true},
          {"label_column", QJsonValue::String, true},
          {"group", QJsonValue::String, false},
          {"model", QJsonValue::String, true},
          {"seed", QJsonValue::Double, true},
          {"name", QJsonValue::String, false}},
         1, 1, false},
        // v1.0 item 4c: a whole text group labelled (data/transform/TextGroups.h, text_label);
        // an empty label clears it.
        {"label.cluster", 1,
         {{"group", QJsonValue::Double, true},
          {"label", QJsonValue::String, true},
          {"name", QJsonValue::String, false}},
         1, 1, false},
        // v1.1b: one column cleaned (data/transform/Cleaning.h): sentinels to missing, a unit
        // conversion, an outlier flag column, or category spellings replaced.
        {"clean.column", 1,
         {{"action", QJsonValue::String, true},   // sentinel | unit | outlier_flag | spelling | mask
          {"column", QJsonValue::String, true},
          {"values", QJsonValue::Array, false},   // sentinel
          {"from", QJsonValue::String, false},    // unit
          {"to", QJsonValue::String, false},      // unit
          {"method", QJsonValue::String, false},  // outlier_flag: iqr | zscore; mask: pseudonym | redact
          {"k", QJsonValue::Double, false},       // outlier_flag
          {"mapping", QJsonValue::Array, false},  // spelling: [{from, to}]
          {"name", QJsonValue::String, false}},
         1, 1, false},
        // v1.2a: two datasets joined on key columns (data/transform/Join.h), inputs = left, right
        {"join.tables", 1,
         {{"type", QJsonValue::String, true},  // inner | left | right | full
          {"keys", QJsonValue::Array, true},   // [{left, right}]
          {"asof", QJsonValue::Object, false},  // v1.2b: {left_time, right_time, direction, tolerance_s}
          {"name", QJsonValue::String, false}},
         2, 2, false},
        // v1.3a: positions on principal components (data/transform/Pca.h); the fitted numbers are
        // part of the step (as text, so they stay exact), so a replay applies them and never fits again
        {"pca.scores", 1,
         {{"columns", QJsonValue::Array, true},
          {"center", QJsonValue::Array, true},   // per column
          {"scale", QJsonValue::Array, true},    // per column
          {"weights", QJsonValue::Array, true},  // per component: one weight per column
          {"name", QJsonValue::String, false}},
         1, 1, false},
        // v1.2 U1: the cluster of every row from a stored k-means or mixture fit (data/transform/Clusters.h);
        // the fitted numbers are text, as for pca.scores, so a replay assigns and never fits again
        {"cluster.assign", 1,
         {{"method", QJsonValue::String, true},    // kmeans | mixture
          {"columns", QJsonValue::Array, true},
          {"center", QJsonValue::Array, true},     // per column (the scaling)
          {"scale", QJsonValue::Array, true},      // per column
          {"centers", QJsonValue::Array, true},    // per cluster: one value per column, scaled
          {"variances", QJsonValue::Array, false}, // mixture: per cluster, per column
          {"weights", QJsonValue::Array, false},   // mixture: per cluster
          {"fit_rows", QJsonValue::String, false}, // "train" (the split's train rows only) or "all"
          {"name", QJsonValue::String, false}},
         1, 1, false},
        // v1.2 U1: HDBSCAN or agglomerative clusters by the AI pack (data/transform/Clusters.h);
        // the worker's result is a Parquet file in the job folder, joined by rowid.
        {"cluster.pack", 1,
         {{"method", QJsonValue::String, true},
          {"columns", QJsonValue::Array, true},
          {"center", QJsonValue::Array, true},
          {"scale", QJsonValue::Array, true},
          {"seed", QJsonValue::Double, true},
          {"k", QJsonValue::Double, false},
          {"min_cluster_size", QJsonValue::Double, false},
          {"eps", QJsonValue::Double, false},          // DBSCAN (v1.4 S3)
          {"min_samples", QJsonValue::Double, false},  // DBSCAN
          {"fit_rows", QJsonValue::String, false},
          {"name", QJsonValue::String, false}},
         1, 1, false},
        // v1.2 U2: anomaly scores from a stored robust-z or Mahalanobis fit (data/transform/Anomalies.h),
        // the numbers as text (as pca.scores): a replay scores and never fits again
        {"anomaly.assign", 1,
         {{"method", QJsonValue::String, true},    // robust_z | mahalanobis
          {"columns", QJsonValue::Array, true},
          {"center", QJsonValue::Array, true},
          {"scale", QJsonValue::Array, true},
          {"threshold", QJsonValue::String, true},
          {"contamination", QJsonValue::Double, true},
          {"precision", QJsonValue::Array, false}, // mahalanobis: p x p
          {"fit_rows", QJsonValue::String, false},
          {"name", QJsonValue::String, false}},
         1, 1, false},
        // v1.2 U2: Isolation Forest or LOF by the AI pack; the worker's Parquet joined by rowid
        {"anomaly.pack", 1,
         {{"method", QJsonValue::String, true},  // isolation_forest | lof
          {"columns", QJsonValue::Array, true},
          {"center", QJsonValue::Array, true},
          {"scale", QJsonValue::Array, true},
          {"contamination", QJsonValue::Double, true},
          {"seed", QJsonValue::Double, true},
          {"fit_rows", QJsonValue::String, false},
          {"name", QJsonValue::String, false}},
         1, 1, false},
        // v1.2 U4: features or a pattern taken out of a text column (data/transform/TextExtract.h)
        {"text.extract", 1,
         {{"column", QJsonValue::String, true},
          {"kind", QJsonValue::String, true},  // features | pattern
          {"features", QJsonValue::Array, false},
          {"pattern", QJsonValue::String, false},
          {"regex", QJsonValue::String, false},
          {"type", QJsonValue::String, false},
          {"output", QJsonValue::String, false},
          {"name", QJsonValue::String, false}},
         1, 1, false},
        // v1.2 U4f: fields filled by the Assistant from a text column; its answers stored as Parquet, joined by rowid
        {"text.fields", 1,
         {{"column", QJsonValue::String, true},
          {"fields", QJsonValue::Array, true},
          {"max_rows", QJsonValue::Double, true},
          {"name", QJsonValue::String, false}},
         1, 1, false},
        // v1.2 U5: Drain3 log templates (template_id, template, param_1..) by the AI pack; the worker's Parquet joined by rowid
        {"log.templates", 1,
         {{"column", QJsonValue::String, true},
          {"similarity", QJsonValue::Double, true},
          {"params", QJsonValue::Double, true},
          {"name", QJsonValue::String, false}},
         1, 1, false},
        // v1.2 U4d: near-duplicate texts (near_dup_group) by the AI pack; the worker's Parquet joined by rowid
        {"text.neardup", 1,
         {{"column", QJsonValue::String, true},
          {"threshold", QJsonValue::Double, true},
          {"model", QJsonValue::String, true},
          {"name", QJsonValue::String, false}},
         1, 1, false},
        // v1.2 U3: a 2-D map (map_x, map_y) by UMAP or t-SNE in the AI pack; the worker's Parquet joined by rowid
        {"map.pack", 1,
         {{"method", QJsonValue::String, true},  // umap | tsne
          {"columns", QJsonValue::Array, true},
          {"center", QJsonValue::Array, true},
          {"scale", QJsonValue::Array, true},
          {"neighbors", QJsonValue::Double, false},
          {"perplexity", QJsonValue::Double, false},
          {"seed", QJsonValue::Double, true},
          {"fit_rows", QJsonValue::String, false},
          {"name", QJsonValue::String, false}},
         1, 1, false},
        // v1.1 C3: a split column (train / validation / test) added to every row (data/transform/Splits.h)
        {"split.assign", 1,
         {{"method", QJsonValue::String, true},  // random | stratified | chronological | group
          {"train", QJsonValue::Double, true},   // whole percentages, sum 100
          {"validation", QJsonValue::Double, true},
          {"test", QJsonValue::Double, true},
          {"seed", QJsonValue::Double, true},
          {"target", QJsonValue::String, false},
          {"time", QJsonValue::String, false},
          {"group", QJsonValue::String, false},
          {"column", QJsonValue::String, true},
          {"name", QJsonValue::String, false}},
         1, 1, false},
        // v1.2c: labelling rules vote on every row (data/transform/LabelRules.h) ...
        {"label.functions", 1,
         {{"functions", QJsonValue::Array, true},  // [{name, kind: values|pattern|sql, label, column, values, pattern, condition}]
          {"name", QJsonValue::String, false}},
         1, 1, false},
        // ... and a person's decisions on single rows; `check` is a checksum of the row's content
        {"label.rows", 1,
         {{"rows", QJsonValue::Array, true},  // [{row, check, label}], an empty label removes the review
          {"name", QJsonValue::String, false}},
         1, 1, false},
    });
    return ops;
}

const char* typeName(QJsonValue::Type t) {
    switch (t) {
        case QJsonValue::Bool: return "a boolean";
        case QJsonValue::Double: return "a number";
        case QJsonValue::String: return "a string";
        case QJsonValue::Array: return "an array";
        case QJsonValue::Object: return "an object";
        default: return "null";
    }
}

bool startsWith(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }

Status bad(const RecipeStep& step, const std::string& msg) {
    return {ErrorCode::InvalidArgument, "recipe step " + (step.id.empty() ? std::string("(no id)") : step.id) +
                                            " (" + step.op + "): " + msg};
}

QJsonObject stepToJson(const RecipeStep& s) {
    QJsonArray inputs;
    for (const auto& i : s.inputs) inputs.append(QString::fromStdString(i));
    return {{"id", QString::fromStdString(s.id)},       {"op", QString::fromStdString(s.op)},
            {"params", s.params},                       {"inputs", inputs},
            {"output", QString::fromStdString(s.output)}, {"created", QString::fromStdString(s.created)},
            {"author", QString::fromStdString(s.author)}, {"enabled", s.enabled}};
}

Result<RecipeStep> stepFromJson(const QJsonValue& v, std::size_t index) {
    const std::string where = "recipe.json: steps[" + std::to_string(index) + "]";
    if (!v.isObject()) return Status{ErrorCode::InvalidArgument, where + " is not an object"};
    const QJsonObject o = v.toObject();
    RecipeStep s;
    for (const char* key : {"id", "op", "output", "created", "author"}) {
        if (!o.value(key).isString()) {
            return Status{ErrorCode::InvalidArgument, where + "." + key + " must be a string"};
        }
    }
    s.id = o.value("id").toString().toStdString();
    s.op = o.value("op").toString().toStdString();
    s.output = o.value("output").toString().toStdString();
    s.created = o.value("created").toString().toStdString();
    s.author = o.value("author").toString().toStdString();
    if (!o.value("params").isObject()) return Status{ErrorCode::InvalidArgument, where + ".params must be an object"};
    s.params = o.value("params").toObject();
    if (!o.value("inputs").isArray()) return Status{ErrorCode::InvalidArgument, where + ".inputs must be an array"};
    for (const auto& i : o.value("inputs").toArray()) {
        if (!i.isString()) return Status{ErrorCode::InvalidArgument, where + ".inputs must hold strings"};
        s.inputs.push_back(i.toString().toStdString());
    }
    if (!o.value("enabled").isBool()) return Status{ErrorCode::InvalidArgument, where + ".enabled must be a boolean"};
    s.enabled = o.value("enabled").toBool();
    return s;
}

}  // namespace

const OpSpec* opSpec(const std::string& op) {
    for (const auto& s : registry()) {
        if (s.name == op) return &s;
    }
    return nullptr;
}

std::vector<std::string> registeredOps() {
    std::vector<std::string> out;
    for (const auto& s : registry()) out.push_back(s.name);
    return out;
}

std::string outputIdFor(const std::string& op, const QJsonObject& params, const std::vector<std::string>& inputs) {
    const OpSpec* spec = opSpec(op);
    QJsonArray in;
    for (const auto& i : inputs) in.append(QString::fromStdString(i));  // order matters (e.g. join sides)
    // QJsonObject keeps keys sorted, so the compact text is canonical.
    const QJsonObject key{{"op", QString::fromStdString(op)},
                          {"engine_version", spec ? spec->engineVersion : 0},
                          {"params", params},
                          {"inputs", in}};
    const QByteArray digest =
        QCryptographicHash::hash(QJsonDocument(key).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256);
    return "ds_" + digest.left(16).toHex().toStdString();
}

Status validateStep(const Recipe& recipe, std::size_t upTo, const RecipeStep& step) {
    if (step.id.empty()) return bad(step, "id is empty");
    if (step.id.size() > 64 || !std::all_of(step.id.begin(), step.id.end(), [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '-'; }))
        return bad(step, "id may only have letters, digits, _ and -");
    const OpSpec* spec = opSpec(step.op);
    if (!spec) return bad(step, "unknown op '" + step.op + "'");

    std::set<std::string> known;
    for (const auto& p : spec->params) {
        known.insert(p.name);
        const QJsonValue v = step.params.value(QString::fromStdString(p.name));
        if (v.isUndefined()) {
            if (p.required) return bad(step, "missing parameter '" + p.name + "'");
            continue;
        }
        if (v.type() != p.type) return bad(step, "parameter '" + p.name + "' must be " + typeName(p.type));
    }
    for (const QString& k : step.params.keys()) {
        if (!known.count(k.toStdString())) return bad(step, "unknown parameter '" + k.toStdString() + "'");
    }

    const int n = int(step.inputs.size());
    if (n < spec->minInputs || n > spec->maxInputs) {
        return bad(step, "takes " + std::to_string(spec->minInputs) + (spec->minInputs == spec->maxInputs ? "" : "-" + std::to_string(spec->maxInputs)) +
                             " input(s), got " + std::to_string(n));
    }
    for (const auto& in : step.inputs) {
        if (startsWith(in, "src_")) continue;
        if (!startsWith(in, "ds_")) return bad(step, "input '" + in + "' is neither a source (src_) nor a dataset (ds_)");
        if (spec->sourceInputsOnly) return bad(step, "input '" + in + "' must be a registered source (src_)");
        const RecipeStep* producer = nullptr;
        for (std::size_t i = 0; i < upTo && i < recipe.steps.size(); ++i) {
            if (recipe.steps[i].output == in) producer = &recipe.steps[i];
        }
        if (!producer) return bad(step, "input '" + in + "' is not produced by an earlier step");
        if (step.enabled && !producer->enabled) {
            return bad(step, "depends on disabled step " + producer->id);
        }
    }

    if (step.output != outputIdFor(step.op, step.params, step.inputs)) {
        return bad(step, "output id does not match the step's content (edited by hand?)");
    }
    if (!isIsoDate(QString::fromStdString(step.created))) return bad(step, "created must be an ISO-8601 date-time");
    for (std::size_t i = 0; i < upTo && i < recipe.steps.size(); ++i) {
        if (recipe.steps[i].id == step.id) return bad(step, "duplicate step id");
        if (recipe.steps[i].output == step.output) return bad(step, "same content as step " + recipe.steps[i].id);
    }
    return Status::ok();
}

Status validateRecipe(const Recipe& recipe) {
    for (std::size_t i = 0; i < recipe.steps.size(); ++i) {
        EDA_RETURN_IF_ERROR(validateStep(recipe, i, recipe.steps[i]));
    }
    return Status::ok();
}

Result<RecipeStep> appendStep(Recipe& recipe, const std::string& op, const QJsonObject& params,
                              const std::vector<std::string>& inputs, const std::string& author) {
    long long next = 1;
    for (const auto& s : recipe.steps) {
        if (startsWith(s.id, "step_")) {
            try {
                next = std::max(next, std::min(std::stoll(s.id.substr(5)), 1000000000000LL) + 1);
            } catch (...) {
            }
        }
    }
    RecipeStep step;
    step.id = "step_" + std::to_string(next);
    step.op = op;
    step.params = params;
    step.inputs = inputs;
    step.output = outputIdFor(op, params, inputs);
    step.created = nowUtc();
    step.author = author;
    EDA_RETURN_IF_ERROR(validateStep(recipe, recipe.steps.size(), step));
    recipe.steps.push_back(step);
    return step;
}

Result<Recipe> loadRecipe(const fs::path& projectDir) { return loadRecipeFile(projectDir / kRecipeFile); }

Result<Recipe> loadRecipeFile(const fs::path& file) {
    auto o = readJsonObject(file);
    if (!o) return o.status();
    auto ver = readSchemaVersion(*o, kRecipeFile);
    if (!ver) return ver.status();
    if (*ver > kRecipeSchemaVersion) {
        return Status{ErrorCode::InvalidArgument, "recipe.json was saved by a newer version of EDA Workbench (schema_version " +
                                                      std::to_string(*ver) + ")"};
    }
    if (*ver < 1) return Status{ErrorCode::InvalidArgument, "recipe.json: schema_version must be >= 1"};
    if (!o->value("steps").isArray()) return Status{ErrorCode::InvalidArgument, "recipe.json: steps must be an array"};
    Recipe r;
    r.schemaVersion = *ver;
    const QJsonArray steps = o->value("steps").toArray();
    for (qsizetype i = 0; i < steps.size(); ++i) {
        auto s = stepFromJson(steps[i], std::size_t(i));
        if (!s) return s.status();
        r.steps.push_back(std::move(s).value());
    }
    EDA_RETURN_IF_ERROR(validateRecipe(r));
    return r;
}

Status saveRecipe(const fs::path& projectDir, const Recipe& recipe) {
    EDA_RETURN_IF_ERROR(validateRecipe(recipe).withContext("refusing to save an invalid recipe"));
    QJsonArray steps;
    for (const auto& s : recipe.steps) steps.append(stepToJson(s));
    return writeJsonAtomic(projectDir / kRecipeFile, QJsonObject{{"schema_version", kRecipeSchemaVersion}, {"steps", steps}});
}

}  // namespace eda::project
