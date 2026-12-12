#pragma once

// Internal helpers of eda_project: atomic JSON object files (QSaveFile) and strict reading.

#include <QJsonObject>
#include <QString>

#include <filesystem>
#include <string>

#include "core/Status.h"

namespace eda::project::detail {

QString qpath(const std::filesystem::path& p);
std::string u8(const std::filesystem::path& p);
std::string nowUtc();                // ISO-8601 UTC, e.g. 2026-11-25T10:00:00Z
bool isIsoDate(const QString& s);

Status writeJsonAtomic(const std::filesystem::path& file, const QJsonObject& obj);
Result<QJsonObject> readJsonObject(const std::filesystem::path& file);
// schema_version must be a whole number (JSON numbers are doubles).
Result<int> readSchemaVersion(const QJsonObject& o, const char* file);

}  // namespace eda::project::detail
