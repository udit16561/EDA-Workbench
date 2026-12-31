#pragma once

#include <set>

#include <QString>

#include <QStringList>

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "assistant/AiRouter.h"
#include "core/WorkPlanner.h"
#include "assistant/ChatBackend.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/duckdb/DuckDb.h"
#include "data/rules/Rules.h"
#include "workers/ModelCompare.h"
#include "workers/PipelineRun.h"
#include "workers/TextGroupJob.h"
#include "workers/WorkerClient.h"

namespace eda::ui {

class JobController;

// Analysis settings from Project settings. One shared object: the data checks, the statistics and
// the charts read it.
struct AnalysisSettings {
    data::rules::RoleOverrides roles;  // chosen column roles, without "text" (see textColumns)
    std::map<std::string, std::pair<double, double>> limits;  // column -> min, max (infinite = open)
    data::rules::energy::Settings energy;                     // domain pack, off by default (ADR-015)
    QString timeZone;     // IANA id; empty = not set (DST check off)
    // Phase U: column names marked as free text (any dataset of the project with that column).
    std::set<std::string> textColumns;
};
// All chosen roles, the text columns included.
data::rules::RoleOverrides roleOverrides(const AnalysisSettings& settings);
// DST transitions of `timeZone` between 1990 and 2040 as naive local epoch-second ranges: spring
// (hours that do not exist) and autumn (hours that occur twice). Empty for an unknown or unset zone.
std::pair<std::vector<std::pair<double, double>>, std::vector<std::pair<double, double>>> dstWindows(const QString& timeZone);
// RuleOptions for the data checks from the settings.
data::rules::RuleOptions ruleOptions(const AnalysisSettings& settings);

// Application services handed to UI components. Owned by the app layer; UI
// classes never construct engines themselves.
struct Services {
    std::shared_ptr<data::Database> database;
    data::DatasetCatalog* catalog = nullptr;
    JobController* jobs = nullptr;
    std::filesystem::path workspaceDir;
    std::filesystem::path logFile;
    workers::WorkerConfig worker;  // optional Python ML worker (may be unavailable)
    // v1.0 item 4: text grouping worker (python_label_worker; may be unavailable). Tests replace
    // the run with `textGroupRunner` (empty = run the worker).
    workers::TextGroupConfig textGroups;
    std::function<Result<workers::TextGroupSummary>(const workers::TextGroupJob&, const CancellationToken*)> textGroupRunner;
    std::function<Result<workers::LabelIssuesSummary>(const workers::LabelIssuesJob&, const CancellationToken*)> labelIssuesRunner;  // v1.2e
    std::function<Result<workers::PackClusterSummary>(const workers::PackClusterJob&, const CancellationToken*)> packClusterRunner;  // v1.2 U1
    std::function<Result<workers::PackAnomalySummary>(const workers::PackAnomalyJob&, const CancellationToken*)> packAnomalyRunner;  // v1.2 U2
    std::function<Result<workers::PackMapSummary>(const workers::PackMapJob&, const CancellationToken*)> packMapRunner;  // v1.2 U3
    std::function<Result<workers::NearDupSummary>(const workers::NearDupJob&, const CancellationToken*)> nearDupRunner;  // v1.2 U4d
    std::function<Result<workers::LogTemplatesSummary>(const workers::LogTemplatesJob&, const CancellationToken*)> logTemplatesRunner;  // v1.2 U5
    std::function<Result<std::vector<workers::SimilarHit>>(const workers::SimilarSearchJob&, const CancellationToken*)> similarSearchRunner;  // U4e
    // v1.3b: compares the models of the model advisor (empty = run `worker`).
    std::function<Result<analytics::ModelComparison>(const workers::CompareJob&, const CancellationToken*)> modelCompareRunner;
    std::function<Result<workers::PipelineOutcome>(const workers::PipelineJob&, const CancellationToken*)> pipelineRunner;  // AI week part 3 (tests)
    std::function<Result<std::vector<workers::HelpSearchHit>>(const workers::HelpSearchJob&, const CancellationToken*)> helpSearchRunner;  // AI week part 5 (tests)
    // Tier 1 local assistant (docs/AI_FEATURES.md §6): null when not installed; then its actions
    // are shown locked with `assistantLockedReason` as the tooltip.
    std::shared_ptr<assistant::IChatBackend> assistant;
    // v1.3 (ADR-017): the AI router behind `assistant` (mode Off / Local / Cloud, data-sharing level,
    // call log, cost). Null in tests that give `assistant` directly. `assistant` is the router when
    // the mode allows a model, else null with `assistantLockedReason`.
    std::shared_ptr<assistant::AiRouter> ai;
    std::string assistantLockedReason;
    std::filesystem::path assistantDir;  // its llama.cpp folder (system check); empty = not available
    // Where Help > Install local assistant… downloads it (empty = the action is not offered:
    // installed already, turned off, or the PC has too little RAM). v1.0 item 5c.
    std::filesystem::path assistantInstallRoot;
    // Window/dock layout file (QSettings INI). Empty = <AppConfigLocation>/layout.ini. Becomes
    // per-project in Phase 1.
    std::filesystem::path layoutFile;
    std::shared_ptr<AnalysisSettings> analysis = std::make_shared<AnalysisSettings>();
    // Column profiles by dataset id, filled by the data page when a dataset is first shown (GUI thread only).
    std::shared_ptr<std::map<int, data::ColumnProfiles>> profiles = std::make_shared<std::map<int, data::ColumnProfiles>>();
    // Tests answer the question before a project with files on other servers opens (empty = ask the user).
    std::function<bool(const QStringList&)> confirmServers;
    std::string resourceProfile;  // "low-spec" shows "Low-spec mode" in the status bar
    plan::Machine machine;        // v1.5 Z1b: the engine's threads and memory and the spill drive, for the long-job dialog
};

// The column roles of a dataset: detected (with its profile when known) plus the user's choices.
data::rules::Roles rolesOf(const Services& services, const data::DatasetInfo& dataset);

}  // namespace eda::ui
