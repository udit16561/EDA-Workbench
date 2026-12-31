#pragma once

// The open project (Phase 1): one .edaproj folder with its project.json and recipe.
// Autosave: every change goes through this class and is written to disk at once,
// atomically (QSaveFile). If a write fails, the in-memory state is rolled back, so
// memory and disk never disagree. There is no "unsaved changes" state.

#include <QJsonArray>
#include <QJsonObject>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "core/Status.h"
#include "project/ProjectFormat.h"
#include "project/Recipe.h"
#include "project/Sources.h"

namespace eda::project {

class ProjectSession {
public:
    static Result<std::unique_ptr<ProjectSession>> create(const std::filesystem::path& dir, const std::string& name,
                                                          const std::string& appVersion);
    static Result<std::unique_ptr<ProjectSession>> open(const std::filesystem::path& dir,
                                                        const std::string& appVersion);

    const std::filesystem::path& dir() const { return dir_; }
    const ProjectInfo& info() const { return info_; }
    const Recipe& recipe() const { return recipe_; }
    const std::vector<SourceRecord>& sources() const { return sources_; }
    const SourceRecord* source(const std::string& id) const;
    // Adds or replaces (same id = same path) a source and saves sources.json.
    Status registerSource(const SourceRecord& rec);

    // Appends a validated step and saves recipe.json.
    Result<RecipeStep> appendStep(const std::string& op, const QJsonObject& params,
                                  const std::vector<std::string>& inputs, const std::string& author);
    // Enables/disables a step and saves recipe.json (refused if it would break a dependency).
    Status setStepEnabled(const std::string& stepId, bool enabled);
    // Sets a project setting and saves project.json.
    Status setSetting(const std::string& key, const std::string& value);
    Status rename(const std::string& name);
    // Saved Statistics results (statistics.json): read from disk, empty when there are none.
    QJsonArray statisticsResults() const;
    Status saveStatisticsResults(const QJsonArray& results);
    // Saved dataset comparisons (comparisons.json), the same way.
    QJsonArray comparisonResults() const;
    Status saveComparisonResults(const QJsonArray& results);
    // The Assistant panel's history (assistant.json): the entries as saved; checked by the panel when read.
    QJsonArray assistantHistory() const;
    Status saveAssistantHistory(const QJsonArray& entries);
    // v1.5 L2: the analyst's answers added to the report (answers.json; analyst::reportEntry each).
    QJsonArray reportAnswers() const;
    Status saveReportAnswers(const QJsonArray& answers);

private:
    ProjectSession(std::filesystem::path dir, ProjectInfo info, Recipe recipe, std::vector<SourceRecord> sources,
                   std::string appVersion);
    Status saveInfo(ProjectInfo next);

    std::filesystem::path dir_;
    ProjectInfo info_;
    Recipe recipe_;
    std::vector<SourceRecord> sources_;
    std::string appVersion_;
};

// Most-recently-used project list, stored as JSON (atomic writes) at a path chosen by the app,
// next to the layout file. Newest first, no duplicates (paths compared case-insensitively on
// Windows), at most kMaxRecent entries. Entries whose folder is gone are kept until prune().
class RecentProjects {
public:
    static constexpr int kMaxRecent = 10;
    explicit RecentProjects(std::filesystem::path file);

    std::vector<std::filesystem::path> list() const;  // re-read from disk every time
    // When each project was last opened from this app (ISO-8601 UTC); empty if not recorded.
    std::string openedAt(const std::filesystem::path& projectDir) const;
    Status touch(const std::filesystem::path& projectDir);   // move/insert at the top
    Status remove(const std::filesystem::path& projectDir);
    Status prune();  // drop entries that are no longer a project folder

private:
    Status write(const std::vector<std::filesystem::path>& items, const std::filesystem::path& opened = {}) const;
    std::filesystem::path file_;
};

// What the Start page shows for a recent project; read off the GUI thread (small JSON files).
struct ProjectSummary {
    bool exists = false;
    std::string name;
    int datasets = 0;        // enabled import.* steps
    std::string modified;    // project.json "modified"
};
ProjectSummary summarizeProject(const std::filesystem::path& dir);

// Project settings keys (ProjectInfo::settings; string values).
namespace settings {
inline constexpr const char* kTimeZone = "time_zone";           // IANA id; empty = not set (DST check off)
inline constexpr const char* kColumnRoles = "column_roles";     // JSON object: column name -> role
inline constexpr const char* kColumnLimits = "column_limits";   // JSON object: column name -> [min, max], null = open
inline constexpr const char* kTextColumns = "text_columns";     // JSON array of column names marked as free text
inline constexpr const char* kPlotStyle = "plot_style";         // JSON object: the project's plot style (docs/STYLE_AND_DS.md B)
inline constexpr const char* kChartStyles = "chart_styles";     // JSON object: chart key -> its own plot style
inline constexpr const char* kChartFormats = "chart_formats";   // v1.1 F: JSON object: gallery chart key -> {format, display}
inline constexpr const char* kDashboards = "dashboards";        // v1.1 D: JSON object: dataset name -> its dashboard
}  // namespace settings

}  // namespace eda::project
