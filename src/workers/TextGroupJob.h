#pragma once
// Native side of the text grouping worker (python_label_worker/label_job.py, v1.0 item 4).
// Parameters travel in a JSON manifest, data as Parquet (id, text in; id, x, y, cluster, outlier
// out); the worker answers with <manifest>.result.json (written atomically). The child runs under
// runProcess: no shell, Job Object, cancellable (cancel file first), time-limited.

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "core/CancellationToken.h"
#include "core/Status.h"

namespace eda::workers {

struct TextGroupConfig {
    std::filesystem::path python;  // python_label_worker/.venv/Scripts/python.exe
    std::filesystem::path script;  // python_label_worker/label_job.py
    std::filesystem::path toolsRoot;  // holds models/ (the AI pack); empty = the worker's default (EDA_TOOLS_ROOT)
    int threads = 4;
    std::chrono::milliseconds timeout{std::chrono::minutes(30)};
};
// Empty when the worker can run; otherwise the reason (for a locked action's tooltip).
std::string textGroupUnavailableReason(const TextGroupConfig& config);
// The same for reading PDF files (pdf_job.py next to the text grouping script).
std::string pdfUnavailableReason(const TextGroupConfig& config);
// Page texts of PDF files as Parquet (file, page, text; data/import/SourceTables.h PdfReader). `jobDir`
// holds the manifest, the result and the logs.
Status readPdfText(const TextGroupConfig& config, const std::vector<std::filesystem::path>& files, const std::filesystem::path& parquet,
                   const std::filesystem::path& jobDir, const CancellationToken* token);
// AI week part 5: Help retrieval (help_job.py next to the text grouping script, MiniLM). The sections are
// the app's own Help pages (small, not user data), so they travel in the manifest.
std::string helpSearchUnavailableReason(const TextGroupConfig& config);
struct HelpSearchJob {
    std::string query;
    std::vector<std::pair<std::string, std::string>> sections;  // id, text
    std::filesystem::path cacheDir, jobDir;
    int topK = 5;
};
struct HelpSearchHit {
    std::string id;
    double score = 0;  // cosine similarity
};
Result<std::vector<HelpSearchHit>> searchHelp(const TextGroupConfig& config, const HelpSearchJob& job, const CancellationToken* token);
// The AI pack (scripts/package_aipack.ps1) unzipped next to the exe: <appDir>/aipack with python/,
// python_label_worker/ and models/. Nothing unless all three are there.
std::optional<TextGroupConfig> findAiPack(const std::filesystem::path& appDir);

struct TextGroupJob {
    std::filesystem::path dataPath;    // Parquet id, text
    std::filesystem::path outputPath;  // Parquet id, x, y, cluster, outlier
    std::filesystem::path cacheDir;    // embedding cache (per model, by text hash)
    std::filesystem::path jobDir;      // manifest, result, logs
    std::string model = "minilm-l6-v2";
    int seed = 42;
    bool exactOutlierScore = false;  // false: approximate from 4096 distinct texts on (QUESTIONS #69)
    std::string clusterMethod = "hdbscan";  // or "dbscan" (v1.4 S3)
};

struct TextGroupCluster {
    int cluster = 0;
    std::int64_t rows = 0;
    std::vector<std::string> keywords;
};
struct TextGroupSummary {
    std::int64_t rows = 0, distinctTexts = 0, noiseRows = 0, cacheHits = 0;
    std::string outlierScore;  // "exact" or "approximate"; empty from an older AI pack
    std::vector<TextGroupCluster> clusters;
};

// Parses a result file; a worker-reported error becomes a Status with its message.
Result<TextGroupSummary> parseTextGroupResult(const std::string& json);
// The worker's result file in `jobDir` (written last, atomically) and its parsed content.
std::filesystem::path textGroupResultPath(const std::filesystem::path& jobDir);
Result<TextGroupSummary> readTextGroupResult(const std::filesystem::path& jobDir);
Result<TextGroupSummary> runTextGroups(const TextGroupConfig& config, const TextGroupJob& job, const CancellationToken* token);

// v1.2e: the label-issue check (python_label_worker/issues_job.py, Cleanlab). Parquet id, text, label[, group]
// in; id, issue, quality, suggested out. Same AI pack and the same manifest/result protocol.
std::string labelIssuesUnavailableReason(const TextGroupConfig& config);
struct LabelIssuesJob {
    std::filesystem::path dataPath, outputPath, cacheDir, jobDir;
    std::string model = "minilm-l6-v2";
    int seed = 42;
    int folds = 5;
};
struct LabelIssuesSummary {
    std::int64_t checkedRows = 0, skippedRows = 0, issues = 0;
    std::vector<std::string> labels;
    bool foldsByGroup = false;
};
Result<LabelIssuesSummary> parseLabelIssuesResult(const std::string& json);
Result<LabelIssuesSummary> readLabelIssuesResult(const std::filesystem::path& jobDir);
Result<LabelIssuesSummary> runLabelIssues(const TextGroupConfig& config, const LabelIssuesJob& job, const CancellationToken* token);

// v1.2 U1: clusters of table rows with HDBSCAN or agglomerative (python_label_worker/cluster_job.py,
// scikit-learn). Parquet id, fit, x0.. (scaled) in; id, cluster, cluster_prob / cluster_distance out.
std::string packClustersUnavailableReason(const TextGroupConfig& config);
struct PackClusterJob {
    std::filesystem::path dataPath, outputPath, jobDir;
    std::string method = "hdbscan";  // or "agglomerative", "dbscan"
    int k = 3, minClusterSize = 0, seed = 42;
    double eps = 0;      // DBSCAN; 0 = the k-distance knee
    int minSamples = 0;  // DBSCAN; 0 = 2 x the number of columns
};
struct PackClusterSummary {
    std::int64_t rows = 0, fitRows = 0, fittedRows = 0, noiseRows = 0;
    std::vector<std::pair<std::string, std::int64_t>> clusters;  // label, rows; the largest first
    double eps = 0;      // DBSCAN: the radius used
    int minSamples = 0;  // DBSCAN
};
Result<PackClusterSummary> parsePackClusterResult(const std::string& json);
Result<PackClusterSummary> readPackClusterResult(const std::filesystem::path& jobDir);
Result<PackClusterSummary> runPackClusters(const TextGroupConfig& config, const PackClusterJob& job, const CancellationToken* token);

// v1.2 U2: unusual rows with Isolation Forest or Local Outlier Factor (python_label_worker/anomaly_job.py).
// Parquet id, fit, x0.. (scaled) in; id, anomaly_score, is_anomaly out.
std::string packAnomaliesUnavailableReason(const TextGroupConfig& config);
struct PackAnomalyJob {
    std::filesystem::path dataPath, outputPath, jobDir;
    std::string method = "isolation_forest";  // or "lof"
    double contamination = 0.01;
    int seed = 42;
};
struct PackAnomalySummary {
    std::int64_t rows = 0, fitRows = 0, fittedRows = 0, flagged = 0, flaggedFitRows = 0;
    double threshold = 0;
};
Result<PackAnomalySummary> parsePackAnomalyResult(const std::string& json);
Result<PackAnomalySummary> readPackAnomalyResult(const std::filesystem::path& jobDir);
Result<PackAnomalySummary> runPackAnomalies(const TextGroupConfig& config, const PackAnomalyJob& job, const CancellationToken* token);

// v1.2 U3: a 2-D map of the rows with UMAP or t-SNE (python_label_worker/map_job.py).
// Parquet id, fit, x0.. (scaled) in; id, map_x, map_y out (NaN: no place).
std::string packMapUnavailableReason(const TextGroupConfig& config);
struct PackMapJob {
    std::filesystem::path dataPath, outputPath, jobDir;
    std::string method = "umap";  // or "tsne"
    int neighbors = 15;
    double perplexity = 30;
    int seed = 42;
};
struct PackMapSummary {
    std::int64_t rows = 0, fitRows = 0, fittedRows = 0, placedRows = 0;
};
Result<PackMapSummary> parsePackMapResult(const std::string& json);
Result<PackMapSummary> readPackMapResult(const std::filesystem::path& jobDir);
Result<PackMapSummary> runPackMap(const TextGroupConfig& config, const PackMapJob& job, const CancellationToken* token);

// v1.2 U4d/e: similar texts on the stored MiniLM embeddings (python_label_worker/similar_job.py).
// Parquet id, text in; near-duplicates: id, near_dup_group out (null outside a group).
std::string similarTextsUnavailableReason(const TextGroupConfig& config);
struct NearDupJob {
    std::filesystem::path dataPath, outputPath, cacheDir, jobDir;
    std::string model = "minilm-l6-v2";
    double threshold = 0.95;
};
struct NearDupGroup {
    int group = 0;
    std::int64_t rows = 0, distinctTexts = 0;
    std::vector<std::int64_t> exampleIds;  // row ids of its most common texts
};
struct NearDupSummary {
    std::int64_t rows = 0, distinctTexts = 0, groups = 0, groupedRows = 0;
    double threshold = 0;
    std::vector<NearDupGroup> top;  // at most 20, the largest first
};
Result<NearDupSummary> parseNearDupResult(const std::string& json);
Result<NearDupSummary> readNearDupResult(const std::filesystem::path& jobDir);
Result<NearDupSummary> runNearDuplicates(const TextGroupConfig& config, const NearDupJob& job, const CancellationToken* token);
struct SimilarSearchJob {
    std::filesystem::path dataPath, cacheDir, jobDir;
    std::string model = "minilm-l6-v2";
    std::string query;                    // typed text, or
    std::optional<std::int64_t> queryId;  // the row whose text is the query (left out of the hits)
    int topK = 50;
};
struct SimilarHit {
    std::int64_t id = 0;
    double score = 0;  // cosine similarity
};
Result<std::vector<SimilarHit>> parseSimilarSearchResult(const std::string& json);
Result<std::vector<SimilarHit>> runSimilarSearch(const TextGroupConfig& config, const SimilarSearchJob& job, const CancellationToken* token);

// v1.2 U5: log templates with Drain3 (python_label_worker/log_job.py). Parquet id, text (the message) in;
// id, template_id, template, param_1 .. param_k out.
std::string logTemplatesUnavailableReason(const TextGroupConfig& config);
struct LogTemplatesJob {
    std::filesystem::path dataPath, outputPath, jobDir;
    double similarity = 0.4;  // Drain's sim_th
    int params = 4;
};
struct LogTemplate {
    int id = 0;
    std::string text;
    std::int64_t rows = 0, exampleId = 0;
};
struct LogTemplatesSummary {
    std::int64_t rows = 0, templates = 0, rareRows = 0, rareTemplates = 0;
    std::vector<LogTemplate> top, rare;  // at most 20 each
};
Result<LogTemplatesSummary> parseLogTemplatesResult(const std::string& json);
Result<LogTemplatesSummary> readLogTemplatesResult(const std::filesystem::path& jobDir);
Result<LogTemplatesSummary> runLogTemplates(const TextGroupConfig& config, const LogTemplatesJob& job, const CancellationToken* token);

}  // namespace eda::workers
