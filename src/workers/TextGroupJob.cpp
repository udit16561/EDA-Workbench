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
    if (job.clusterMethod != "hdbscan") m.insert("cluster_method", QString::fromStdString(job.clusterMethod));
    EDA_RETURN_IF_ERROR(runScript(config, config.script, job.jobDir, m, "text grouping", token));
    return readTextGroupResult(job.jobDir);
}

Result<PackClusterSummary> runPackClusters(const TextGroupConfig& config, const PackClusterJob& job, const CancellationToken* token) {
    if (const std::string why = packClustersUnavailableReason(config); !why.empty()) return Status(ErrorCode::NotFound, why);
    const auto str = [](const fs::path& p) { return QString::fromStdWString(p.wstring()); };
    const QJsonObject m{{"manifest_version", 1},
                        {"job_id", "clusters"},
                        {"data_path", str(job.dataPath)},
                        {"output_path", str(job.outputPath)},
                        {"method", QString::fromStdString(job.method)},
                        {"k", job.k},
                        {"min_cluster_size", job.minClusterSize},
                        {"eps", job.eps},
                        {"min_samples", job.minSamples},
                        {"seed", job.seed},
                        {"threads", std::max(1, config.threads)}};
    EDA_RETURN_IF_ERROR(runScript(config, config.script.parent_path() / "cluster_job.py", job.jobDir, m, "clusters", token));
    return readPackClusterResult(job.jobDir);
}

Result<PackAnomalySummary> runPackAnomalies(const TextGroupConfig& config, const PackAnomalyJob& job, const CancellationToken* token) {
    if (const std::string why = packAnomaliesUnavailableReason(config); !why.empty()) return Status(ErrorCode::NotFound, why);
    const auto str = [](const fs::path& p) { return QString::fromStdWString(p.wstring()); };
    const QJsonObject m{{"manifest_version", 1},
                        {"job_id", "anomalies"},
                        {"data_path", str(job.dataPath)},
                        {"output_path", str(job.outputPath)},
                        {"method", QString::fromStdString(job.method)},
                        {"contamination", job.contamination},
                        {"seed", job.seed},
                        {"threads", std::max(1, config.threads)}};
    EDA_RETURN_IF_ERROR(runScript(config, config.script.parent_path() / "anomaly_job.py", job.jobDir, m, "anomalies", token));
    return readPackAnomalyResult(job.jobDir);
}

Result<PackMapSummary> runPackMap(const TextGroupConfig& config, const PackMapJob& job, const CancellationToken* token) {
    if (const std::string why = packMapUnavailableReason(config); !why.empty()) return Status(ErrorCode::NotFound, why);
    const auto str = [](const fs::path& p) { return QString::fromStdWString(p.wstring()); };
    const QJsonObject m{{"manifest_version", 1},
                        {"job_id", "map"},
                        {"data_path", str(job.dataPath)},
                        {"output_path", str(job.outputPath)},
                        {"method", QString::fromStdString(job.method)},
                        {"neighbors", job.neighbors},
                        {"perplexity", job.perplexity},
                        {"seed", job.seed},
                        {"threads", std::max(1, config.threads)}};
    EDA_RETURN_IF_ERROR(runScript(config, config.script.parent_path() / "map_job.py", job.jobDir, m, "map", token));
    return readPackMapResult(job.jobDir);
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

std::string packClustersUnavailableReason(const TextGroupConfig& config) {
    std::error_code ec;
    if (config.python.empty() || !fs::exists(config.python, ec))
        return "HDBSCAN, agglomerative and DBSCAN clusters need the AI pack: unzip it into the folder of EDAWorkbench.exe and restart.";
    if (config.script.empty() || !fs::exists(config.script.parent_path() / "cluster_job.py", ec))
        return "this AI pack cannot find clusters: replace it with the one that belongs to this version.";
    return {};
}

Result<PackClusterSummary> parsePackClusterResult(const std::string& json) {
    QJsonParseError perr;
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(json), &perr);
    if (!doc.isObject()) return Status(ErrorCode::Internal, "clusters result is not a JSON object: " + perr.errorString().toStdString());
    const QJsonObject o = doc.object();
    if (o.value("status").toString() != "ok")
        return Status(ErrorCode::InvalidArgument,
                      o.value("error").toObject().value("message").toString(QStringLiteral("finding the clusters failed")).toStdString());
    PackClusterSummary s;
    s.rows = o.value("rows").toInteger();
    s.fitRows = o.value("fit_rows").toInteger();
    s.fittedRows = o.value("fitted_rows").toInteger();
    s.noiseRows = o.value("noise_rows").toInteger();
    s.eps = o.value("eps").toDouble(0);
    s.minSamples = o.value("min_samples").toInt(0);
    for (const QJsonValue v : o.value("clusters").toArray())
        s.clusters.emplace_back(v.toObject().value("cluster").toString().toStdString(), v.toObject().value("rows").toInteger());
    return s;
}

Result<PackClusterSummary> readPackClusterResult(const fs::path& jobDir) {
    std::ifstream f(textGroupResultPath(jobDir), std::ios::binary);
    if (!f) return Status(ErrorCode::NotFound, "no clusters result in " + jobDir.string());
    std::ostringstream ss;
    ss << f.rdbuf();
    return parsePackClusterResult(ss.str());
}

std::string packAnomaliesUnavailableReason(const TextGroupConfig& config) {
    std::error_code ec;
    if (config.python.empty() || !fs::exists(config.python, ec))
        return "Isolation Forest and Local Outlier Factor need the AI pack: unzip it into the folder of EDAWorkbench.exe and restart.";
    if (config.script.empty() || !fs::exists(config.script.parent_path() / "anomaly_job.py", ec))
        return "this AI pack cannot find unusual rows: replace it with the one that belongs to this version.";
    return {};
}

Result<PackAnomalySummary> parsePackAnomalyResult(const std::string& json) {
    QJsonParseError perr;
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(json), &perr);
    if (!doc.isObject()) return Status(ErrorCode::Internal, "anomalies result is not a JSON object: " + perr.errorString().toStdString());
    const QJsonObject o = doc.object();
    if (o.value("status").toString() != "ok")
        return Status(ErrorCode::InvalidArgument,
                      o.value("error").toObject().value("message").toString(QStringLiteral("finding unusual rows failed")).toStdString());
    PackAnomalySummary s;
    s.rows = o.value("rows").toInteger();
    s.fitRows = o.value("fit_rows").toInteger();
    s.fittedRows = o.value("fitted_rows").toInteger();
    s.flagged = o.value("flagged").toInteger();
    s.flaggedFitRows = o.value("flagged_fit_rows").toInteger();
    s.threshold = o.value("threshold").toDouble();
    return s;
}

Result<PackAnomalySummary> readPackAnomalyResult(const fs::path& jobDir) {
    std::ifstream f(textGroupResultPath(jobDir), std::ios::binary);
    if (!f) return Status(ErrorCode::NotFound, "no anomalies result in " + jobDir.string());
    std::ostringstream ss;
    ss << f.rdbuf();
    return parsePackAnomalyResult(ss.str());
}

std::string packMapUnavailableReason(const TextGroupConfig& config) {
    std::error_code ec;
    if (config.python.empty() || !fs::exists(config.python, ec))
        return "UMAP and t-SNE maps need the AI pack: unzip it into the folder of EDAWorkbench.exe and restart.";
    if (config.script.empty() || !fs::exists(config.script.parent_path() / "map_job.py", ec))
        return "this AI pack cannot draw maps: replace it with the one that belongs to this version.";
    return {};
}

Result<PackMapSummary> parsePackMapResult(const std::string& json) {
    QJsonParseError perr;
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(json), &perr);
    if (!doc.isObject()) return Status(ErrorCode::Internal, "map result is not a JSON object: " + perr.errorString().toStdString());
    const QJsonObject o = doc.object();
    if (o.value("status").toString() != "ok")
        return Status(ErrorCode::InvalidArgument,
                      o.value("error").toObject().value("message").toString(QStringLiteral("making the map failed")).toStdString());
    PackMapSummary s;
    s.rows = o.value("rows").toInteger();
    s.fitRows = o.value("fit_rows").toInteger();
    s.fittedRows = o.value("fitted_rows").toInteger();
    s.placedRows = o.value("placed_rows").toInteger();
    return s;
}

Result<PackMapSummary> readPackMapResult(const fs::path& jobDir) {
    std::ifstream f(textGroupResultPath(jobDir), std::ios::binary);
    if (!f) return Status(ErrorCode::NotFound, "no map result in " + jobDir.string());
    std::ostringstream ss;
    ss << f.rdbuf();
    return parsePackMapResult(ss.str());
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

std::string similarTextsUnavailableReason(const TextGroupConfig& config) {
    std::error_code ec;
    if (config.python.empty() || !fs::exists(config.python, ec))
        return "near-duplicates and search by meaning need the AI pack: unzip it into the folder of EDAWorkbench.exe and restart.";
    if (config.script.empty() || !fs::exists(config.script.parent_path() / "similar_job.py", ec))
        return "this AI pack cannot compare texts: replace it with the one that belongs to this version.";
    return {};
}

namespace {
Result<QJsonObject> similarResult(const std::string& json, const char* what) {
    QJsonParseError perr;
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(json), &perr);
    if (!doc.isObject()) return Status(ErrorCode::Internal, std::string(what) + " result is not a JSON object: " + perr.errorString().toStdString());
    const QJsonObject o = doc.object();
    if (o.value("status").toString() != "ok")
        return Status(ErrorCode::InvalidArgument,
                      o.value("error").toObject().value("message").toString(QStringLiteral("%1 failed").arg(QLatin1String(what))).toStdString());
    return o;
}

std::string readResultText(const fs::path& jobDir) {
    std::ifstream f(textGroupResultPath(jobDir), std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}
}  // namespace

Result<NearDupSummary> parseNearDupResult(const std::string& json) {
    EDA_ASSIGN_OR_RETURN(QJsonObject o, similarResult(json, "near-duplicates"));
    NearDupSummary s;
    s.rows = o.value("rows").toInteger();
    s.distinctTexts = o.value("distinct_texts").toInteger();
    s.groups = o.value("groups").toInteger();
    s.groupedRows = o.value("grouped_rows").toInteger();
    s.threshold = o.value("threshold").toDouble();
    for (const QJsonValue v : o.value("top").toArray()) {
        const QJsonObject g = v.toObject();
        NearDupGroup x{g.value("group").toInt(), g.value("rows").toInteger(), g.value("distinct_texts").toInteger(), {}};
        for (const QJsonValue id : g.value("example_ids").toArray()) x.exampleIds.push_back(id.toInteger());
        s.top.push_back(std::move(x));
    }
    return s;
}

Result<NearDupSummary> readNearDupResult(const fs::path& jobDir) {
    if (!fs::exists(textGroupResultPath(jobDir))) return Status(ErrorCode::NotFound, "no near-duplicates result in " + jobDir.string());
    return parseNearDupResult(readResultText(jobDir));
}

Result<NearDupSummary> runNearDuplicates(const TextGroupConfig& config, const NearDupJob& job, const CancellationToken* token) {
    if (const std::string why = similarTextsUnavailableReason(config); !why.empty()) return Status(ErrorCode::NotFound, why);
    std::error_code ec;
    fs::create_directories(job.cacheDir, ec);
    const auto str = [](const fs::path& p) { return QString::fromStdWString(p.wstring()); };
    const QJsonObject m{{"manifest_version", 1},
                        {"job_id", "near-duplicates"},
                        {"task", "near_duplicates"},
                        {"data_path", str(job.dataPath)},
                        {"output_path", str(job.outputPath)},
                        {"cache_dir", str(job.cacheDir)},
                        {"model", QString::fromStdString(job.model)},
                        {"threshold", job.threshold},
                        {"threads", std::max(1, config.threads)}};
    EDA_RETURN_IF_ERROR(runScript(config, config.script.parent_path() / "similar_job.py", job.jobDir, m, "near-duplicates", token));
    return readNearDupResult(job.jobDir);
}

Result<std::vector<SimilarHit>> parseSimilarSearchResult(const std::string& json) {
    EDA_ASSIGN_OR_RETURN(QJsonObject o, similarResult(json, "search"));
    std::vector<SimilarHit> hits;
    for (const QJsonValue v : o.value("hits").toArray()) hits.push_back({v.toObject().value("id").toInteger(), v.toObject().value("score").toDouble()});
    return hits;
}

Result<std::vector<SimilarHit>> runSimilarSearch(const TextGroupConfig& config, const SimilarSearchJob& job, const CancellationToken* token) {
    if (const std::string why = similarTextsUnavailableReason(config); !why.empty()) return Status(ErrorCode::NotFound, why);
    std::error_code ec;
    fs::create_directories(job.cacheDir, ec);
    const auto str = [](const fs::path& p) { return QString::fromStdWString(p.wstring()); };
    QJsonObject m{{"manifest_version", 1},
                  {"job_id", "search"},
                  {"task", "search"},
                  {"data_path", str(job.dataPath)},
                  {"cache_dir", str(job.cacheDir)},
                  {"model", QString::fromStdString(job.model)},
                  {"top_k", job.topK},
                  {"threads", std::max(1, config.threads)}};
    if (job.queryId) m.insert("query_id", qint64(*job.queryId));
    else m.insert("query", QString::fromStdString(job.query));
    EDA_RETURN_IF_ERROR(runScript(config, config.script.parent_path() / "similar_job.py", job.jobDir, m, "search", token));
    return parseSimilarSearchResult(readResultText(job.jobDir));
}

std::string logTemplatesUnavailableReason(const TextGroupConfig& config) {
    std::error_code ec;
    if (config.python.empty() || !fs::exists(config.python, ec))
        return "log templates need the AI pack: unzip it into the folder of EDAWorkbench.exe and restart.";
    if (config.script.empty() || !fs::exists(config.script.parent_path() / "log_job.py", ec))
        return "this AI pack cannot find log templates: replace it with the one that belongs to this version.";
    return {};
}

Result<LogTemplatesSummary> parseLogTemplatesResult(const std::string& json) {
    EDA_ASSIGN_OR_RETURN(QJsonObject o, similarResult(json, "log templates"));
    LogTemplatesSummary s;
    s.rows = o.value("rows").toInteger();
    s.templates = o.value("templates").toInteger();
    s.rareRows = o.value("rare_rows").toInteger();
    s.rareTemplates = o.value("rare_templates").toInteger();
    const auto list = [](const QJsonArray& a) {
        std::vector<LogTemplate> out;
        for (const QJsonValue v : a) {
            const QJsonObject t = v.toObject();
            out.push_back({t.value("template_id").toInt(), t.value("template").toString().toStdString(), t.value("rows").toInteger(),
                           t.value("example_id").toInteger()});
        }
        return out;
    };
    s.top = list(o.value("top").toArray());
    s.rare = list(o.value("rare").toArray());
    return s;
}

Result<LogTemplatesSummary> readLogTemplatesResult(const fs::path& jobDir) {
    if (!fs::exists(textGroupResultPath(jobDir))) return Status(ErrorCode::NotFound, "no log templates result in " + jobDir.string());
    return parseLogTemplatesResult(readResultText(jobDir));
}

Result<LogTemplatesSummary> runLogTemplates(const TextGroupConfig& config, const LogTemplatesJob& job, const CancellationToken* token) {
    if (const std::string why = logTemplatesUnavailableReason(config); !why.empty()) return Status(ErrorCode::NotFound, why);
    const auto str = [](const fs::path& p) { return QString::fromStdWString(p.wstring()); };
    const QJsonObject m{{"manifest_version", 1},          {"job_id", "log-templates"},     {"data_path", str(job.dataPath)},
                        {"output_path", str(job.outputPath)}, {"similarity", job.similarity}, {"params", job.params}};
    EDA_RETURN_IF_ERROR(runScript(config, config.script.parent_path() / "log_job.py", job.jobDir, m, "log templates", token));
    return readLogTemplatesResult(job.jobDir);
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
