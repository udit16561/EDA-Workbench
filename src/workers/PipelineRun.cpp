#include "workers/PipelineRun.h"

#include <QJsonArray>
#include <QJsonDocument>

#include <cmath>

#include "workers/TextGroupJob.h"

namespace eda::workers {

namespace fs = std::filesystem;

namespace {

Status invalid(const std::string& why) { return {ErrorCode::Internal, "the result of the pipeline cannot be used: " + why}; }
QString qs(const std::string& s) { return QString::fromStdString(s); }

}  // namespace

std::string pipelineUnavailableReason(const WorkerConfig& config) {
    std::error_code ec;
    if (!checkAvailability(config).available) return "running a pipeline needs the AI pack: unzip it into the folder of EDAWorkbench.exe and restart.";
    if (!fs::is_regular_file(config.workerSrc / "eda_worker" / "pipeline_core.py", ec))
        return "this AI pack cannot run pipelines: replace it with the one that belongs to this version.";
    return {};
}

std::string pipelineManifest(const PipelineJob& job, const std::string& jobId, const fs::path& cancelFile) {
    QJsonArray inputs, confirmed;
    for (std::size_t i = 0; i < job.inputs.size(); ++i)
        inputs.append(QJsonObject{{"column", QStringLiteral("f%1").arg(i)}, {"name", qs(job.inputs[i].column)}, {"type", qs(job.inputs[i].type)}});
    for (const auto c : job.card.plan.confirmed) confirmed.append(analytics::toString(c));
    const QJsonObject card = QJsonDocument::fromJson(QByteArray::fromStdString(analytics::pipeline::toJson(job.card))).object();
    const QJsonObject m{{"manifest_version", 1},
                        {"kind", "pipeline"},
                        {"job_id", qs(jobId)},
                        {"data_path", QString::fromStdWString(job.dataPath.wstring())},
                        {"inputs", inputs},
                        {"confirmed", confirmed},
                        {"card", card},
                        {"cancel_file", QString::fromStdWString(cancelFile.wstring())}};
    return QJsonDocument(m).toJson(QJsonDocument::Indented).toStdString();
}

Result<PipelineOutcome> parsePipeline(const std::string& json, const std::string& jobId, const PipelineJob& job) {
    if (const std::string why = validateResultEnvelope(json, jobId); !why.empty()) return invalid(why);
    const QJsonObject doc = QJsonDocument::fromJson(QByteArray::fromStdString(json)).object();
    if (doc["status"].toString() != "ok") return Status(ErrorCode::InvalidArgument, doc["error"].toObject()["message"].toString().toStdString());
    const QJsonObject r = doc["pipeline"].toObject();
    const auto& card = job.card;
    if (r["validation"].toString() != analytics::toString(card.validation.kind)) return invalid("another validation");
    if (card.metrics.empty() || r["metric"].toString() != qs(card.metrics.front())) return invalid("another score");
    if (r["models"].toArray().isEmpty()) return invalid("no model");
    if (r["seed"].toInt() != card.seed) return invalid("another seed");
    const bool time = card.validation.kind == analytics::ModelValidation::Chronological || card.validation.kind == analytics::ModelValidation::ChronologicalGroup;
    const bool groups = card.validation.kind == analytics::ModelValidation::Group || card.validation.kind == analytics::ModelValidation::ChronologicalGroup;
    for (const QJsonValue v : r["folds"].toArray()) {  // measured, not assumed
        const QJsonObject f = v.toObject();
        if (f["shared_rows"].toInt(-1) != 0) return invalid("a fold mixes training and test rows");
        if (time && f["train_rows_not_before_test"].toInt(-1) != 0) return invalid("a fold trains on rows after its test rows");
        if (groups && f["shared_groups"].toInt(-1) != 0) return invalid("a fold has groups on both sides");
    }
    PipelineOutcome out;
    out.result = r;
    out.chosen = r["chosen"].toString().toStdString();
    out.metric = card.metrics.front();
    out.holdout = r["holdout"].toObject()[qs(out.metric)].toDouble(std::nan(""));
    return out;
}

Result<PipelineOutcome> runPipeline(const WorkerConfig& config, const PipelineJob& job, const CancellationToken* token) {
    for (const auto k : analytics::kConfirmations)
        if (!job.card.plan.confirmed.count(k)) return Status(ErrorCode::InvalidArgument, std::string("not confirmed yet: ") + analytics::toString(k));
    if (const std::string why = pipelineUnavailableReason(config); !why.empty()) return Status(ErrorCode::NotFound, why);
    const std::string jobId = makeJobId("pipeline");
    const fs::path jobDir = config.jobsRoot / ("job-" + jobId);
    EDA_ASSIGN_OR_RETURN(WorkerResult r, runWorkerManifest(config, jobId, pipelineManifest(job, jobId, jobDir / "cancel.request"), token,
                                                           WorkloadProfile::HeavyMl, jobDir, validateResultEnvelope));
    if (r.status == "cancelled") return Status::cancelled();
    if (r.ok()) return parsePipeline(r.resultJson, jobId, job);
    QString message = qs(r.errorMessage.empty() ? r.status : r.errorMessage);
    for (std::size_t i = job.inputs.size(); i-- > 0;)
        message.replace(QStringLiteral("'f%1'").arg(i), QLatin1Char('\'') + qs(job.inputs[i].column) + QLatin1Char('\''));
    return Status(r.status == "error" ? ErrorCode::InvalidArgument : ErrorCode::Internal, message.toStdString());
}

}  // namespace eda::workers
