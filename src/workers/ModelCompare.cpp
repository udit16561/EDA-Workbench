#include "workers/ModelCompare.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <cmath>
#include <iterator>
#include <set>

#include "workers/TextGroupJob.h"

namespace eda::workers {

namespace fs = std::filesystem;
using analytics::ModelComparison;

namespace {

Status invalid(const std::string& why) { return {ErrorCode::Internal, "the result of the model comparison cannot be used: " + why}; }

QString qs(const std::string& s) { return QString::fromStdString(s); }

const char* const kModels[] = {"baseline", "linear", "random_forest", "gradient_boosting"};

// One finite number per fold.
bool scores(const QJsonValue& v, const QString& metric, std::size_t folds, std::vector<double>& out) {
    for (const QJsonValue s : v.toArray()) {
        const QJsonValue score = s.toObject()[metric];
        if (!score.isDouble() || !std::isfinite(score.toDouble())) return false;
        out.push_back(score.toDouble());
    }
    return out.size() == folds;
}

}  // namespace

std::string modelCompareUnavailableReason(const WorkerConfig& config) {
    std::error_code ec;
    if (!checkAvailability(config).available) return "comparing models needs the AI pack: unzip it into the folder of EDAWorkbench.exe and restart.";
    if (!fs::is_regular_file(config.workerSrc / "eda_worker" / "compare.py", ec))
        return "this AI pack cannot compare models: replace it with the one that belongs to this version.";
    return {};
}

bool useAiPackWorker(const fs::path& appDir, WorkerConfig& config) {
    const auto pack = findAiPack(appDir);
    if (!pack) return false;
    WorkerConfig c = config;
    c.python = pack->python;
    c.workerSrc = pack->toolsRoot / "python_worker" / "src";
    if (!modelCompareUnavailableReason(c).empty()) return false;
    config = c;
    return true;
}

std::string compareManifest(const CompareJob& job, const std::string& jobId, const fs::path& cancelFile) {
    QJsonArray inputs, confirmed;
    for (std::size_t i = 0; i < job.inputs.size(); ++i)
        inputs.append(QJsonObject{{"column", QStringLiteral("f%1").arg(i)}, {"type", job.inputs[i].number ? "number" : "category"}});
    for (const auto c : job.plan.confirmed) confirmed.append(analytics::toString(c));
    const QJsonObject m{{"manifest_version", 1},
                        {"kind", "compare"},
                        {"job_id", qs(jobId)},
                        {"data_path", QString::fromStdWString(job.dataPath.wstring())},
                        {"task", analytics::toString(job.plan.task)},
                        {"inputs", inputs},
                        {"confirmed", confirmed},
                        {"validation", analytics::toString(analytics::validationFor(job.plan))},
                        {"folds", job.plan.folds},
                        {"seed", job.seed},
                        {"cancel_file", QString::fromStdWString(cancelFile.wstring())}};
    return QJsonDocument(m).toJson(QJsonDocument::Indented).toStdString();
}

Result<ModelComparison> parseComparison(const std::string& json, const std::string& jobId, const CompareJob& job) {
    if (const std::string why = validateResultEnvelope(json, jobId); !why.empty()) return invalid(why);
    const QJsonObject doc = QJsonDocument::fromJson(QByteArray::fromStdString(json)).object();
    if (doc["status"].toString() != "ok") return Status(ErrorCode::InvalidArgument, doc["error"].toObject()["message"].toString().toStdString());
    const QJsonObject r = doc["comparison"].toObject();
    const bool classes = job.plan.task == analytics::ModelTask::Classification;
    const bool time = !job.plan.time.empty(), group = !job.plan.group.empty();

    ModelComparison c;
    c.task = job.plan.task;
    c.validation = analytics::validationFor(job.plan);
    c.metric = classes ? "balanced_accuracy" : "mae";
    c.higherIsBetter = classes;
    c.rows = std::uint64_t(r["rows"].toInteger());
    if (r["task"].toString() != analytics::toString(c.task)) return invalid("another task");
    if (r["validation"].toString() != analytics::toString(c.validation)) return invalid("another validation");
    if (r["preprocessing_fit_on"].toString() != "train") return invalid("the preprocessing must be learned from the training rows only");
    if (r["metric"].toString() != qs(c.metric) || r["higher_is_better"].toBool(!classes) != classes) return invalid("another score");
    std::set<std::string> confirmed;
    for (const QJsonValue v : r["confirmed"].toArray()) confirmed.insert(v.toString().toStdString());
    for (const auto k : analytics::kConfirmations)
        if (!confirmed.count(analytics::toString(k))) return invalid("not every confirmation was passed on");

    for (const QJsonValue v : r["folds"].toArray()) {
        const QJsonObject o = v.toObject();
        bool complete = true;
        const auto get = [&](const char* key) {
            const qint64 n = o[key].toInteger(-1);
            complete = complete && n >= 0;
            return std::uint64_t(n);
        };
        const auto when = [&](const char* key) {
            bool ok = false;
            const qint64 us = o[key].toString().toLongLong(&ok);
            complete = complete && ok;
            return std::int64_t(us);
        };
        analytics::ComparisonFold f;
        f.fold = o["fold"].toInt();
        f.trainRows = get("train_rows");
        f.testRows = get("test_rows");
        f.sharedRows = get("shared_rows");
        f.repeatedRows = get("repeated_rows");
        f.unseenClassRows = get("unseen_class_rows");
        if (time) {
            f.trainUntil = when("train_until");
            f.testFrom = when("test_from");
            f.testUntil = when("test_until");
            f.trainRowsNotBeforeTest = get("train_rows_not_before_test");
        }
        if (group) {
            f.trainGroups = get("train_groups");
            f.testGroups = get("test_groups");
            f.sharedGroups = get("shared_groups");
        }
        if (!complete) return invalid("the audit of a fold is incomplete");
        if (f.sharedRows || f.trainRowsNotBeforeTest || f.sharedGroups || (time && f.trainUntil >= f.testFrom))
            return invalid("fold " + std::to_string(f.fold) + " mixes training and test rows");
        c.folds.push_back(f);
    }
    if (c.folds.size() < 2) return invalid("fewer than two folds");
    for (const QJsonValue v : r["skipped"].toArray())
        c.skipped.push_back("Fold " + std::to_string(v.toObject()["fold"].toInt()) + ": " + v.toObject()["reason"].toString().toStdString());

    const QJsonArray models = r["models"].toArray();
    if (models.size() != qsizetype(std::size(kModels))) return invalid("a model is missing");
    for (qsizetype i = 0; i < models.size(); ++i) {
        const QJsonObject o = models[i].toObject();
        analytics::ComparedModel m;
        m.id = o["name"].toString().toStdString();
        if (m.id != kModels[i]) return invalid("the models are not the expected ones");
        if (!scores(o["test"], qs(c.metric), c.folds.size(), m.test) || !scores(o["train"], qs(c.metric), c.folds.size(), m.train))
            return invalid("the scores of a model are incomplete");
        // Two classes: ROC AUC per fold (a worker of an older AI pack has none; then the list stays empty).
        if (!scores(o["test"], QStringLiteral("roc_auc"), c.folds.size(), m.testAuc)) m.testAuc.clear();
        c.models.push_back(std::move(m));
    }
    const QJsonArray alone = r["single_inputs"].toArray();
    if (alone.size() != qsizetype(job.inputs.size())) return invalid("the audit of an input is missing");
    for (qsizetype i = 0; i < alone.size(); ++i) {
        const QJsonObject o = alone[i].toObject();
        if (o["column"].toString() != QStringLiteral("f%1").arg(i) || !o["score"].isDouble()) return invalid("the audit of an input is incomplete");
        c.alone.emplace_back(job.inputs[std::size_t(i)].column, o["score"].toDouble());
        if (o["roc_auc"].isDouble()) c.aloneAuc.emplace_back(job.inputs[std::size_t(i)].column, o["roc_auc"].toDouble());
    }
    return c;
}

Result<ModelComparison> runModelComparison(const WorkerConfig& config, const CompareJob& job, const CancellationToken* token) {
    for (const auto k : analytics::kConfirmations)
        if (!job.plan.confirmed.count(k)) return Status(ErrorCode::InvalidArgument, std::string("not confirmed yet: ") + analytics::toString(k));
    if (const std::string why = modelCompareUnavailableReason(config); !why.empty()) return Status(ErrorCode::NotFound, why);
    const std::string jobId = makeJobId("compare");
    const fs::path jobDir = config.jobsRoot / ("job-" + jobId);
    EDA_ASSIGN_OR_RETURN(WorkerResult r, runWorkerManifest(config, jobId, compareManifest(job, jobId, jobDir / "cancel.request"), token,
                                                           WorkloadProfile::HeavyMl, jobDir, validateResultEnvelope));
    if (r.status == "cancelled") return Status::cancelled();
    if (r.ok()) return parseComparison(r.resultJson, jobId, job);
    // The worker knows the inputs as f0, f1, ...
    QString message = qs(r.errorMessage.empty() ? r.status : r.errorMessage);
    for (std::size_t i = job.inputs.size(); i-- > 0;)
        message.replace(QStringLiteral("'f%1'").arg(i), QLatin1Char('\'') + qs(job.inputs[i].column) + QLatin1Char('\''));
    return Status(r.status == "error" ? ErrorCode::InvalidArgument : ErrorCode::Internal, message.toStdString());
}

}  // namespace eda::workers
