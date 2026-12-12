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

}  // namespace eda::workers
