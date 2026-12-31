#pragma once
// AI week part 2: the data audit in the project (audit.json, schemas/audit.schema.json). One entry
// per dataset version (recipe output id): the latest audit of it, and the findings the user
// dismissed (remembered by finding id, also across new audits of the same version). Read strictly:
// a wrong type refuses the file, which is then never overwritten.

#include <QJsonObject>

#include <filesystem>
#include <set>
#include <string>

#include "analytics/Audit.h"
#include "core/Status.h"

namespace eda::project {

inline constexpr const char* kAuditFile = "audit.json";
inline constexpr int kMaxAudits = 200;  // dataset versions kept

QJsonObject auditJson(const analytics::audit::Result& r, const std::string& datasetOutput, const std::string& timeUtc, const std::string& appVersion);
Result<analytics::audit::Result> auditFromJson(const QJsonObject& entry);

struct SavedAudit {
    analytics::audit::Result result;
    std::string datasetOutput, timeUtc, appVersion;
    std::set<std::string> dismissed;  // finding ids
};

// The entry for a dataset version; NotFound when there is none (or no file).
Result<SavedAudit> readAudit(const std::filesystem::path& projectDir, const std::string& datasetOutput);
// Replaces the entry of the same dataset version; keeps its dismissals.
Status writeAudit(const std::filesystem::path& projectDir, const analytics::audit::Result& r, const std::string& datasetOutput,
                  const std::string& appVersion);
Status setDismissed(const std::filesystem::path& projectDir, const std::string& datasetOutput, const std::string& findingId, bool dismissed);

// v1.5 Z1b: the checkpoint of a running audit (audit-checkpoint.json, one per project): written after each
// finished step, read to resume after the app was closed or the PC slept, removed when the audit completes.
inline constexpr const char* kAuditCheckpointFile = "audit-checkpoint.json";
struct AuditCheckpoint {
    analytics::audit::Result partial;
    std::string datasetOutput;
    int stepsDone = 0, stepsTotal = 0;
};
Status writeAuditCheckpoint(const std::filesystem::path& projectDir, const analytics::audit::Result& partial, const std::string& datasetOutput);
// NotFound when there is none for this dataset version (or the file is unreadable: a fresh audit is the safe answer).
Result<AuditCheckpoint> readAuditCheckpoint(const std::filesystem::path& projectDir, const std::string& datasetOutput);
void removeAuditCheckpoint(const std::filesystem::path& projectDir);

}  // namespace eda::project
