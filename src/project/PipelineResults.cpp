#include "project/PipelineResults.h"

#include <QJsonDocument>

#include <cmath>

#include "project/JsonIo.h"

namespace eda::project {

namespace {

Status bad(const std::string& what) { return {ErrorCode::InvalidArgument, std::string(kPipelinesFile) + ": " + what}; }
QString qs(const std::string& s) { return QString::fromStdString(s); }

}  // namespace

QJsonObject pipelineResultJson(const std::string& cardJson, const QJsonObject& result, const std::string& dataset, const std::string& datasetOutput,
                               const std::string& timeUtc, const std::string& appVersion) {
    return QJsonObject{{"card", QJsonDocument::fromJson(QByteArray::fromStdString(cardJson)).object()},
                       {"result", result},
                       {"dataset", qs(dataset)},
                       {"dataset_output", qs(datasetOutput)},
                       {"time_utc", qs(timeUtc)},
                       {"app_version", qs(appVersion)}};
}

Status checkPipelineResult(const QJsonObject& e) {
    for (const char* k : {"dataset", "dataset_output", "time_utc", "app_version"})
        if (!e[k].isString()) return bad(std::string("an entry without a text ") + k);
    const QJsonObject card = e["card"].toObject(), r = e["result"].toObject();
    if (!e["card"].isObject() || !card["steps"].isArray() || !card["candidates"].isArray() || !card["validation"].isObject() || !card["target"].isString())
        return bad("an entry without a complete card");
    if (!e["result"].isObject() || !r["models"].isArray() || r["models"].toArray().isEmpty() || !r["chosen"].isString() || !r["metric"].isString() ||
        !r["folds"].isArray() || !r["holdout"].isObject())
        return bad("an entry without a complete result");
    for (const QJsonValue v : r["models"].toArray()) {
        const QJsonObject m = v.toObject();
        if (!m["model"].isString() || !m["test"].isArray() || !(m["mean"].isDouble() || m["mean"].isNull())) return bad("a model without its scores");
    }
    return Status::ok();
}

Result<QJsonArray> readPipelineResults(const std::filesystem::path& dir) {
    const auto file = dir / kPipelinesFile;
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) return QJsonArray{};
    EDA_ASSIGN_OR_RETURN(QJsonObject o, detail::readJsonObject(file));
    if (o["schema_version"].toInt(-1) != 1 || !o["results"].isArray()) return bad("unknown schema version or no results list");
    const QJsonArray a = o["results"].toArray();
    if (a.size() > kMaxPipelineResults) return bad("too many results");
    for (const QJsonValue v : a) {
        if (!v.isObject()) return bad("an entry is not an object");
        EDA_RETURN_IF_ERROR(checkPipelineResult(v.toObject()));
    }
    return a;
}

Status appendPipelineResult(const std::filesystem::path& dir, const QJsonObject& entry) {
    EDA_RETURN_IF_ERROR(checkPipelineResult(entry));
    EDA_ASSIGN_OR_RETURN(QJsonArray a, readPipelineResults(dir));  // a damaged file is never overwritten
    a.append(entry);
    while (a.size() > kMaxPipelineResults) a.removeFirst();
    return detail::writeJsonAtomic(dir / kPipelinesFile, QJsonObject{{"schema_version", 1}, {"results", a}});
}

}  // namespace eda::project
