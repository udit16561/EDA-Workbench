#include "project/ModelResults.h"

#include <QString>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <set>

#include "project/JsonIo.h"
#include "project/ProjectFormat.h"

namespace eda::project {
namespace {

QString qs(const std::string& s) { return QString::fromStdString(s); }

constexpr qsizetype kMaxText = 10000;
constexpr qsizetype kMaxAudit = 1000;
constexpr qsizetype kMaxFolds = 10;
constexpr qsizetype kMaxModels = 8;

bool text(const QJsonValue& v) { return v.isString() && v.toString().size() <= kMaxText; }
bool whole(const QJsonValue& v) {
    const double d = v.toDouble(-1);
    return v.isDouble() && d >= 0 && d <= 1e15 && std::floor(d) == d;
}

template <class Check>
bool list(const QJsonValue& v, qsizetype max, Check check) {
    if (!v.isArray()) return false;
    const QJsonArray a = v.toArray();
    return a.size() <= max && std::all_of(a.begin(), a.end(), check);
}

bool texts(const QJsonObject& o, std::initializer_list<const char*> keys) {
    return std::all_of(keys.begin(), keys.end(), [&](const char* k) { return text(o.value(QLatin1String(k))); });
}

QJsonArray auditJson(const std::vector<analytics::AuditItem>& items, const char* when) {
    QJsonArray out;
    for (const auto& i : items) {
        const char* level = i.level == analytics::AuditLevel::Warning ? "warning" : i.level == analytics::AuditLevel::Note ? "note" : "passed";
        out.append(QJsonObject{{"when", when}, {"level", level}, {"title", qs(i.title)}, {"detail", qs(i.detail)}});
    }
    return out;
}

QJsonArray numbers(const std::vector<double>& v) {
    QJsonArray out;
    for (double x : v) out.append(x);  // a score that is not finite becomes null, and the entry is refused
    return out;
}

}  // namespace

QJsonObject modelResultJson(const analytics::AdvisorPlan& plan, const analytics::AdvisorFacts& facts, const std::vector<std::string>& inputs,
                            const analytics::ModelComparison& c, const std::string& dataset, const std::string& datasetOutput,
                            const std::string& timeUtc, const std::string& appVersion) {
    QJsonArray used, folds, skipped, models;
    for (const auto& i : inputs) used.append(qs(i));
    for (const auto& f : c.folds)
        folds.append(QJsonObject{{"fold", f.fold}, {"train_rows", double(f.trainRows)}, {"test_rows", double(f.testRows)}});
    for (const auto& s : c.skipped) skipped.append(qs(s));
    for (const auto& m : c.models)
        models.append(QJsonObject{{"id", qs(m.id)}, {"title", qs(analytics::modelTitle(m.id, c.task))}, {"test", numbers(m.test)},
                                  {"train", numbers(m.train)}});
    const auto best = analytics::recommend(c);
    QJsonArray audit = auditJson(analytics::auditInputs(plan, facts, inputs), "before");
    for (const auto& i : auditJson(analytics::auditComparison(c), "measured")) audit.append(i);
    return QJsonObject{{"time", qs(timeUtc)},
                       {"app_version", qs(appVersion)},
                       {"dataset", qs(dataset)},
                       {"dataset_output", qs(datasetOutput)},
                       {"confirmed", QJsonObject{{"target", qs(plan.target)}, {"task", analytics::toString(plan.task)}, {"time", qs(plan.time)},
                                                 {"groups", qs(plan.group)}, {"validation", analytics::toString(c.validation)},
                                                 {"folds", plan.folds}}},
                       {"inputs", used},
                       {"metric", qs(c.metric)},
                       {"higher_is_better", c.higherIsBetter},
                       {"rows", double(c.rows)},
                       {"folds", folds},
                       {"skipped", skipped},
                       {"models", models},
                       {"suggested", QJsonObject{{"model", qs(best.model)}, {"text", qs(best.text)}}},
                       {"audit", audit}};
}

Status checkModelResult(const QJsonObject& o) {
    const auto bad = [](const char* what) {
        return Status{ErrorCode::InvalidArgument, std::string(kModelResultsFile) + ": a result has no valid " + what};
    };
    if (!texts(o, {"time", "app_version", "dataset", "dataset_output", "metric"})) return bad("text field");
    const QJsonObject c = o.value("confirmed").toObject();
    if (!texts(c, {"target", "task", "time", "groups", "validation"}) || !whole(c.value("folds"))) return bad("set of confirmed answers");
    if (!o.value("higher_is_better").isBool() || !whole(o.value("rows"))) return bad("row count");
    if (!list(o.value("inputs"), qsizetype(analytics::kMaxModelInputs), [](const QJsonValue& v) { return text(v); })) return bad("list of inputs");
    if (!list(o.value("skipped"), kMaxAudit, [](const QJsonValue& v) { return text(v); })) return bad("list of skipped folds");
    if (!list(o.value("folds"), kMaxFolds, [](const QJsonValue& v) {
            const QJsonObject f = v.toObject();
            return whole(f.value("fold")) && whole(f.value("train_rows")) && whole(f.value("test_rows"));
        }))
        return bad("list of folds");
    const qsizetype folds = o.value("folds").toArray().size();
    const auto scores = [folds](const QJsonValue& v) {
        return list(v, folds, [](const QJsonValue& x) { return x.isDouble() && std::isfinite(x.toDouble()); }) && v.toArray().size() == folds;
    };
    if (!list(o.value("models"), kMaxModels, [&](const QJsonValue& v) {
            const QJsonObject m = v.toObject();
            return texts(m, {"id", "title"}) && scores(m.value("test")) && scores(m.value("train"));
        }))
        return bad("list of scores");
    if (!texts(o.value("suggested").toObject(), {"model", "text"})) return bad("suggestion");
    if (!list(o.value("audit"), kMaxAudit, [](const QJsonValue& v) { return texts(v.toObject(), {"when", "level", "title", "detail"}); }))
        return bad("leakage audit");
    return Status::ok();
}

Result<QJsonArray> readModelResults(const std::filesystem::path& projectDir) {
    const auto file = projectDir / kModelResultsFile;
    std::error_code ec;
    if (!std::filesystem::exists(file, ec) && !ec) return QJsonArray{};
    EDA_ASSIGN_OR_RETURN(QJsonObject o, detail::readJsonObject(file));
    EDA_ASSIGN_OR_RETURN(int version, detail::readSchemaVersion(o, kModelResultsFile));
    if (version != 1) return Status{ErrorCode::InvalidArgument, std::string(kModelResultsFile) + " was written by a newer version"};
    const QJsonArray results = o.value("results").toArray();
    if (!o.value("results").isArray() || results.size() > kMaxModelResults)
        return Status{ErrorCode::InvalidArgument, std::string(kModelResultsFile) + " has no valid list of results"};
    for (const auto& v : results) EDA_RETURN_IF_ERROR(checkModelResult(v.toObject()));
    return results;
}

Status writeModelResults(const std::filesystem::path& projectDir, const QJsonArray& results) {
    if (results.size() > kMaxModelResults)
        return {ErrorCode::InvalidArgument, "a project keeps at most " + std::to_string(kMaxModelResults) + " model comparisons"};
    for (const auto& v : results) EDA_RETURN_IF_ERROR(checkModelResult(v.toObject()));
    if (auto old = readModelResults(projectDir); !old) return old.status();
    return detail::writeJsonAtomic(projectDir / kModelResultsFile, QJsonObject{{"schema_version", 1}, {"results", results}});
}

VersionState versionState(const Recipe& recipe, const std::string& resultOutput, const std::string& currentOutput) {
    if (resultOutput.empty()) return VersionState::Unknown;
    const auto produced = [&](const std::string& output) -> const RecipeStep* {
        for (const auto& s : recipe.steps)
            if (s.enabled && s.output == output) return &s;
        return nullptr;
    };
    if (!produced(resultOutput)) return VersionState::Outdated;  // its step was disabled or is gone
    if (currentOutput.empty()) return VersionState::Unknown;
    if (resultOutput == currentOutput) return VersionState::Same;
    // Is one of the two made from the other? Then they are versions of the same data.
    const auto madeFrom = [&](const std::string& later, const std::string& earlier) {
        std::set<std::string> seen;
        std::vector<std::string> open{later};
        while (!open.empty()) {
            const std::string at = open.back();
            open.pop_back();
            if (at == earlier) return true;
            if (!seen.insert(at).second) continue;
            if (const RecipeStep* s = produced(at)) open.insert(open.end(), s->inputs.begin(), s->inputs.end());
        }
        return false;
    };
    return madeFrom(currentOutput, resultOutput) || madeFrom(resultOutput, currentOutput) ? VersionState::Outdated : VersionState::OtherDataset;
}

}  // namespace eda::project
