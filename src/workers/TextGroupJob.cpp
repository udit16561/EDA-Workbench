#include "workers/TextGroupJob.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <algorithm>
#include <fstream>
#include <sstream>

#include "workers/WorkerProcess.h"

namespace eda::workers {
namespace fs = std::filesystem;

std::string textGroupUnavailableReason(const TextGroupConfig& config) {
    std::error_code ec;
    if (config.python.empty() || !fs::exists(config.python, ec)) return "this needs the AI pack: unzip it into the folder of EDAWorkbench.exe and restart.";
    if (config.script.empty() || !fs::exists(config.script, ec)) return "the text grouping worker script is missing (label_job.py).";
    return {};
}

std::string pdfUnavailableReason(const TextGroupConfig& config) {
    std::error_code ec;
    if (config.python.empty() || !fs::exists(config.python, ec))
        return "reading PDF files needs the AI pack: unzip it into the folder of EDAWorkbench.exe and restart.";
    if (config.script.empty() || !fs::exists(config.script.parent_path() / "pdf_job.py", ec))
        return "this AI pack cannot read PDF files: replace it with the one that belongs to this version.";
    return {};
}

std::string helpSearchUnavailableReason(const TextGroupConfig& config) {
    std::error_code ec;
    if (config.python.empty() || !fs::exists(config.python, ec))
        return "Searching by meaning needs the AI pack: unzip it into the folder of EDAWorkbench.exe and restart.";
    if (config.script.empty() || !fs::exists(config.script.parent_path() / "help_job.py", ec))
        return "This AI pack cannot search the Help by meaning: replace it with the one that belongs to this version.";
    return {};
}

std::optional<TextGroupConfig> findAiPack(const fs::path& appDir) {
    TextGroupConfig c;
    c.toolsRoot = appDir / "aipack";
    c.python = c.toolsRoot / "python" / "python.exe";
    c.script = c.toolsRoot / "python_label_worker" / "label_job.py";
    std::error_code ec;
    if (!textGroupUnavailableReason(c).empty() || !fs::is_directory(c.toolsRoot / "models", ec)) return std::nullopt;
    return c;
}

Result<TextGroupSummary> parseTextGroupResult(const std::string& json) {
    QJsonParseError perr;
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(json), &perr);
    if (!doc.isObject()) return Status(ErrorCode::Internal, "text grouping result is not a JSON object: " + perr.errorString().toStdString());
    const QJsonObject o = doc.object();
    if (o.value("status").toString() != "ok") {
        const QJsonObject e = o.value("error").toObject();
        return Status(ErrorCode::InvalidArgument, e.value("message").toString(QStringLiteral("text grouping failed")).toStdString());
    }
    TextGroupSummary s;
    s.rows = o.value("rows").toInteger();
    s.distinctTexts = o.value("distinct_texts").toInteger();
    s.noiseRows = o.value("noise_rows").toInteger();
    s.cacheHits = o.value("cache_hits").toInteger();
    s.outlierScore = o.value("outlier_score").toString().toStdString();
    for (const QJsonValue v : o.value("clusters").toArray()) {
        const QJsonObject c = v.toObject();
        TextGroupCluster g;
        g.cluster = c.value("cluster").toInt();
        g.rows = c.value("rows").toInteger();
        for (const QJsonValue k : c.value("keywords").toArray()) g.keywords.push_back(k.toString().toStdString());
        s.clusters.push_back(std::move(g));
    }
    return s;
}

std::string labelIssuesUnavailableReason(const TextGroupConfig& config) {
    if (const std::string why = textGroupUnavailableReason(config); !why.empty()) return why;
    std::error_code ec;
    if (!fs::exists(config.script.parent_path() / "issues_job.py", ec))
        return "this AI pack cannot check labels: replace it with the one that belongs to this version.";
    return {};
}

Result<LabelIssuesSummary> parseLabelIssuesResult(const std::string& json) {
    QJsonParseError perr;
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(json), &perr);
    if (!doc.isObject()) return Status(ErrorCode::Internal, "label check result is not a JSON object: " + perr.errorString().toStdString());
    const QJsonObject o = doc.object();
    if (o.value("status").toString() != "ok")
        return Status(ErrorCode::InvalidArgument,
                      o.value("error").toObject().value("message").toString(QStringLiteral("the label check failed")).toStdString());
    LabelIssuesSummary s;
    s.checkedRows = o.value("checked_rows").toInteger();
    s.skippedRows = o.value("skipped_rows").toInteger();
    s.issues = o.value("issues").toInteger();
    s.foldsByGroup = o.value("folds_by_group").toBool();
    for (const QJsonValue v : o.value("labels").toArray()) s.labels.push_back(v.toString().toStdString());
    return s;
}

Result<LabelIssuesSummary> readLabelIssuesResult(const fs::path& jobDir) {
    std::ifstream f(textGroupResultPath(jobDir), std::ios::binary);
    if (!f) return Status(ErrorCode::NotFound, "no label check result in " + jobDir.string());
    std::ostringstream ss;
    ss << f.rdbuf();
    return parseLabelIssuesResult(ss.str());
}

fs::path textGroupResultPath(const fs::path& jobDir) { return jobDir / "manifest.json.result.json"; }

Result<TextGroupSummary> readTextGroupResult(const fs::path& jobDir) {
    std::ifstream f(textGroupResultPath(jobDir), std::ios::binary);
    if (!f) return Status(ErrorCode::NotFound, "no text grouping result in " + jobDir.string());
    std::ostringstream ss;
    ss << f.rdbuf();
    return parseTextGroupResult(ss.str());
}

namespace {

// Runs a worker script: manifest.json in, manifest.json.result.json out.
Status runScript(const TextGroupConfig& config, const fs::path& script, const fs::path& jobDir, QJsonObject manifest, const std::string& what,
                 const CancellationToken* token) {
    std::error_code ec;
    fs::create_directories(jobDir, ec);
    const fs::path path = jobDir / "manifest.json";
    const fs::path result = textGroupResultPath(jobDir);
    const fs::path cancel = jobDir / "cancel.request";
    fs::remove(result, ec);
    fs::remove(cancel, ec);
    manifest.insert("cancel_file", QString::fromStdWString(cancel.wstring()));
    {
        std::ofstream f(path, std::ios::binary);
        f << QJsonDocument(manifest).toJson().toStdString();
        if (!f) return Status(ErrorCode::IoError, "cannot write " + path.string());
    }
    ProcessSpec spec;
    spec.executable = config.python;
    spec.args = {L"-I", L"-X", L"utf8", script.wstring(), path.wstring()};
    spec.workingDirectory = jobDir;
    // numba's cache file names are ~110 characters: below a project folder they pass MAX_PATH.
    const fs::path numba = fs::temp_directory_path(ec) / "eda-workbench" / "numba";
    spec.environment = {{L"HF_HUB_OFFLINE", L"1"}, {L"TRANSFORMERS_OFFLINE", L"1"}, {L"CUDA_VISIBLE_DEVICES", L""}, {L"ORT_DISABLE_TELEMETRY", L"1"},
                        {L"PYTHONDONTWRITEBYTECODE", L"1"}, {L"NUMBA_CACHE_DIR", numba.wstring()}};
    if (!config.toolsRoot.empty()) spec.environment.push_back({L"EDA_TOOLS_ROOT", config.toolsRoot.wstring()});
    spec.stdoutPath = jobDir / "worker.stdout.log";
    spec.stderrPath = jobDir / "worker.stderr.log";
    spec.timeout = config.timeout;
    spec.token = token;
    spec.cancelRequestFile = cancel;
    EDA_ASSIGN_OR_RETURN(ProcessOutcome out, runProcess(spec));
    if (out.end == ProcessEnd::Cancelled) return Status::cancelled();
    if (out.end == ProcessEnd::TimedOut) return Status(ErrorCode::Internal, what + " timed out");
    if (!fs::exists(result, ec))
        return Status(ErrorCode::Internal, what + " worker exited with code " + std::to_string(out.exitCode) + " without a result (see " +
                                               spec.stderrPath.string() + ")");
    return Status::ok();
}

}  // namespace

Result<TextGroupSummary> runTextGroups(const TextGroupConfig& config, const TextGroupJob& job, const CancellationToken* token) {
    if (const std::string why = textGroupUnavailableReason(config); !why.empty()) return Status(ErrorCode::NotFound, why);
    std::error_code ec;
    fs::create_directories(job.cacheDir, ec);
    const auto str = [](const fs::path& p) { return QString::fromStdWString(p.wstring()); };
    QJsonObject m{{"manifest_version", 1},
                  {"job_id", "text-groups"},
                  {"data_path", str(job.dataPath)},
                  {"output_path", str(job.outputPath)},
                  {"cache_dir", str(job.cacheDir)},
                  {"model", QString::fromStdString(job.model)},
                  {"threads", std::max(1, config.threads)},
                  {"seed", job.seed}};
    if (job.exactOutlierScore) m.insert("outlier_score", "exact");
    EDA_RETURN_IF_ERROR(runScript(config, config.script, job.jobDir, m, "text grouping", token));
    return readTextGroupResult(job.jobDir);
}

Result<LabelIssuesSummary> runLabelIssues(const TextGroupConfig& config, const LabelIssuesJob& job, const CancellationToken* token) {
    if (const std::string why = labelIssuesUnavailableReason(config); !why.empty()) return Status(ErrorCode::NotFound, why);
    std::error_code ec;
    fs::create_directories(job.cacheDir, ec);
    const auto str = [](const fs::path& p) { return QString::fromStdWString(p.wstring()); };
    const QJsonObject m{{"manifest_version", 1},
                        {"job_id", "label-issues"},
                        {"data_path", str(job.dataPath)},
                        {"output_path", str(job.outputPath)},
                        {"cache_dir", str(job.cacheDir)},
                        {"model", QString::fromStdString(job.model)},
                        {"threads", std::max(1, config.threads)},
                        {"seed", job.seed},
                        {"folds", job.folds}};
    EDA_RETURN_IF_ERROR(runScript(config, config.script.parent_path() / "issues_job.py", job.jobDir, m, "label check", token));
    return readLabelIssuesResult(job.jobDir);
}

Status readPdfText(const TextGroupConfig& config, const std::vector<fs::path>& files, const fs::path& parquet, const fs::path& jobDir,
                   const CancellationToken* token) {
    if (const std::string why = pdfUnavailableReason(config); !why.empty()) return Status(ErrorCode::NotFound, why);
    QJsonArray names;
    for (const auto& f : files) names.append(QString::fromStdWString(f.wstring()));
    const QJsonObject m{{"files", names}, {"output_path", QString::fromStdWString(parquet.wstring())}};
    EDA_RETURN_IF_ERROR(runScript(config, config.script.parent_path() / "pdf_job.py", jobDir, m, "reading PDF files", token));
    std::ifstream f(textGroupResultPath(jobDir), std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    const QJsonObject o = QJsonDocument::fromJson(QByteArray::fromStdString(ss.str())).object();
    if (o.value("status").toString() == "ok") return Status::ok();
    return Status(ErrorCode::InvalidArgument,
                  o.value("error").toObject().value("message").toString(QStringLiteral("the PDF files could not be read")).toStdString());
}

Result<std::vector<HelpSearchHit>> searchHelp(const TextGroupConfig& config, const HelpSearchJob& job, const CancellationToken* token) {
    if (const std::string why = helpSearchUnavailableReason(config); !why.empty()) return Status(ErrorCode::NotFound, why);
    QJsonArray sections;
    for (const auto& [id, text] : job.sections) sections.append(QJsonObject{{"id", QString::fromStdString(id)}, {"text", QString::fromStdString(text)}});
    const QJsonObject m{{"manifest_version", 1}, {"query", QString::fromStdString(job.query)}, {"sections", sections},
                        {"cache_dir", QString::fromStdWString(job.cacheDir.wstring())}, {"threads", config.threads}, {"top_k", job.topK}};
    EDA_RETURN_IF_ERROR(runScript(config, config.script.parent_path() / "help_job.py", job.jobDir, m, "searching the Help", token));
    std::ifstream f(textGroupResultPath(job.jobDir), std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    const QJsonObject o = QJsonDocument::fromJson(QByteArray::fromStdString(ss.str())).object();
    if (o.value("status").toString() != "ok")
        return Status(ErrorCode::InvalidArgument, o.value("error").toObject().value("message").toString(QStringLiteral("the Help search failed")).toStdString());
    std::vector<HelpSearchHit> hits;
    for (const QJsonValue v : o.value("hits").toArray()) hits.push_back({v.toObject().value("id").toString().toStdString(), v.toObject().value("score").toDouble()});
    return hits;
}

}  // namespace eda::workers
