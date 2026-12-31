#pragma once

// The `.edaproj` project folder (UPGRADE_PLAN §5.1, Phase 1).
//
//   MyProject.edaproj/
//     project.json     schema_version, name, created, modified, app_version, settings
//     recipe.json      ordered recipe steps (Phase 1 recipe model; starts empty)
//     statistics.json  saved Statistics results, oldest first (v1.0; absent until the first test)
//     comparisons.json saved dataset comparisons, oldest first (v1.1 C2; absent until the first)
//     advisor.json     saved model advisor results, oldest first (v1.1 C5; absent until the first)
//     validation.json  validation rules per dataset (v1.1 C4; absent until saved; --run applies them)
//     snapshots/  charts/  models/  reports/  logs/
//
// project.json follows schemas/project.schema.json. Files are written atomically
// (QSaveFile: temp file + rename), so a crash never leaves a half-written file.
// Keys this version does not know are kept when the file is saved again.
// The module uses Qt Core for JSON only (like eda_workers); no GUI.

#include <filesystem>
#include <map>
#include <string>

#include "core/Status.h"

namespace eda::project {

inline constexpr int kSchemaVersion = 1;
inline constexpr const char* kExtension = ".edaproj";
inline constexpr const char* kProjectFile = "project.json";
inline constexpr const char* kRecipeFile = "recipe.json";
inline constexpr const char* kStatisticsFile = "statistics.json";
inline constexpr const char* kComparisonsFile = "comparisons.json";
inline constexpr const char* kAnswersFile = "answers.json";  // v1.5 L2: answers added to the report (Explore > Answer)
inline constexpr const char* kAssistantFile = "assistant.json";  // v1.1: the Assistant panel's questions and answers
inline constexpr const char* kValidationFile = "validation.json";
inline constexpr const char* kModelResultsFile = "advisor.json";
inline constexpr const char* kSubfolders[] = {"snapshots", "charts", "models", "reports", "logs"};

struct ProjectInfo {
    int schemaVersion = kSchemaVersion;
    std::string name;        // UTF-8
    std::string created;     // ISO-8601 UTC, e.g. 2026-11-25T10:00:00Z
    std::string modified;    // ISO-8601 UTC, updated on every save
    std::string appVersion;  // version of the app that last saved the project
    std::map<std::string, std::string> settings;  // project settings (string values for now)
};

// Creates a new project folder. `dir` must end with ".edaproj" and must not exist
// (or be an empty folder). `name` must be non-empty.
Result<ProjectInfo> createProject(const std::filesystem::path& dir, const std::string& name,
                                  const std::string& appVersion);

// Reads and validates project.json and checks that recipe.json exists.
// A project written by a newer schema version is refused (never silently downgraded).
Result<ProjectInfo> openProject(const std::filesystem::path& dir);

// Writes project.json atomically; sets info.modified to now. Unknown keys already in
// the file are preserved.
Status saveProjectInfo(const std::filesystem::path& dir, ProjectInfo& info);

// True if `dir` has the .edaproj extension and contains project.json.
bool looksLikeProject(const std::filesystem::path& dir);

}  // namespace eda::project
