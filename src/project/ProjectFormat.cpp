#include "project/ProjectFormat.h"

#include "core/Paths.h"

#include "project/JsonIo.h"
#include "project/Recipe.h"

#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QString>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <system_error>

namespace eda::project {
namespace fs = std::filesystem;
using namespace detail;

namespace {

// Characters of the longest file name the app writes inside a project (a report, with QSaveFile's suffix).
constexpr std::size_t kLongestInside = sizeof("/reports/report-20261231-235959.html.XXXXXX") - 1;

bool hasProjectExtension(const fs::path& dir) {
    std::string ext = u8(dir.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return ext == kExtension;
}

}  // namespace

bool looksLikeProject(const fs::path& dir) {
    std::error_code ec;
    return hasProjectExtension(dir) && fs::is_regular_file(dir / kProjectFile, ec);
}

Result<ProjectInfo> createProject(const fs::path& dir, const std::string& name, const std::string& appVersion) {
    if (!hasProjectExtension(dir)) {
        return Status{ErrorCode::InvalidArgument, "a project folder must end with .edaproj: " + u8(dir)};
    }
    if (name.empty()) return Status{ErrorCode::InvalidArgument, "project name is empty"};
    if (Status s = checkPathLength(dir, kLongestInside); !s.isOk()) return s;
    std::error_code ec;
    const bool existed = fs::exists(dir, ec);
    if (existed && (!fs::is_directory(dir, ec) || !fs::is_empty(dir, ec))) {
        return Status{ErrorCode::InvalidArgument, "folder already exists and is not empty: " + u8(dir)};
    }
    auto fail = [&](Status s) -> Result<ProjectInfo> {
        if (!existed) fs::remove_all(dir, ec);  // never leave a half-made project behind
        return s;
    };
    fs::create_directories(dir, ec);
    if (ec) return fail({ErrorCode::IoError, "cannot create " + u8(dir) + ": " + ec.message()});
    for (const char* sub : kSubfolders) {
        fs::create_directory(dir / sub, ec);
        if (ec) return fail({ErrorCode::IoError, "cannot create " + u8(dir / sub) + ": " + ec.message()});
    }
    QJsonObject recipe{{"schema_version", kSchemaVersion}, {"steps", QJsonArray{}}};
    if (Status s = writeJsonAtomic(dir / kRecipeFile, recipe); !s.isOk()) return fail(s);

    ProjectInfo info;
    info.name = name;
    info.created = nowUtc();
    info.appVersion = appVersion;
    if (Status s = saveProjectInfo(dir, info); !s.isOk()) return fail(s);
    return info;
}

Result<ProjectInfo> openProject(const fs::path& dir) {
    std::error_code ec;
    if (Status s = checkPathLength(dir, kLongestInside); !s.isOk()) return s;
    if (!fs::is_directory(dir, ec)) return Status{ErrorCode::NotFound, "project folder not found: " + u8(dir)};
    auto ctx = [&](Status s) { return s.withContext("while opening " + u8(dir)); };

    auto po = readJsonObject(dir / kProjectFile);
    if (!po) return ctx(po.status());
    const QJsonObject& o = *po;

    auto ver = readSchemaVersion(o, kProjectFile);
    if (!ver) return ctx(ver.status());
    if (*ver > kSchemaVersion) {
        return ctx({ErrorCode::InvalidArgument,
                    "the project was saved by a newer version of EDA Workbench (schema_version " +
                        std::to_string(*ver) + "; this version reads up to " + std::to_string(kSchemaVersion) + ")"});
    }
    if (*ver < 1) return ctx({ErrorCode::InvalidArgument, "project.json: schema_version must be >= 1"});

    ProjectInfo info;
    info.schemaVersion = *ver;
    const QJsonValue name = o.value("name");
    if (!name.isString() || name.toString().isEmpty()) {
        return ctx({ErrorCode::InvalidArgument, "project.json: name must be a non-empty string"});
    }
    info.name = name.toString().toStdString();
    const QJsonValue created = o.value("created");
    if (!created.isString() || !isIsoDate(created.toString())) {
        return ctx({ErrorCode::InvalidArgument, "project.json: created must be an ISO-8601 date-time"});
    }
    info.created = created.toString().toStdString();
    if (o.contains("modified")) {
        if (!o.value("modified").isString() || !isIsoDate(o.value("modified").toString())) {
            return ctx({ErrorCode::InvalidArgument, "project.json: modified must be an ISO-8601 date-time"});
        }
        info.modified = o.value("modified").toString().toStdString();
    }
    if (o.contains("app_version")) {
        if (!o.value("app_version").isString()) {
            return ctx({ErrorCode::InvalidArgument, "project.json: app_version must be a string"});
        }
        info.appVersion = o.value("app_version").toString().toStdString();
    }
    if (o.contains("settings")) {
        if (!o.value("settings").isObject()) {
            return ctx({ErrorCode::InvalidArgument, "project.json: settings must be an object"});
        }
        const QJsonObject s = o.value("settings").toObject();
        for (auto it = s.begin(); it != s.end(); ++it) {
            if (!it.value().isString()) {
                return ctx({ErrorCode::InvalidArgument,
                            "project.json: settings." + it.key().toStdString() + " must be a string"});
            }
            info.settings[it.key().toStdString()] = it.value().toString().toStdString();
        }
    }

    // the full recipe check (registry, params, inputs, content-addressed outputs)
    if (auto r = loadRecipe(dir); !r) return ctx(r.status());
    return info;
}

Status saveProjectInfo(const fs::path& dir, ProjectInfo& info) {
    if (info.name.empty()) return {ErrorCode::InvalidArgument, "project name is empty"};
    const fs::path file = dir / kProjectFile;
    QJsonObject o;
    std::error_code ec;
    if (fs::exists(file, ec)) {
        auto existing = readJsonObject(file);
        if (!existing) return existing.status().withContext("refusing to overwrite an unreadable project.json");
        o = *existing;  // keep keys this version does not know
    }
    info.schemaVersion = kSchemaVersion;
    info.modified = nowUtc();
    if (info.created.empty()) info.created = info.modified;
    QJsonObject settings;
    for (const auto& [k, v] : info.settings) settings.insert(QString::fromStdString(k), QString::fromStdString(v));
    o.insert("schema_version", kSchemaVersion);
    o.insert("name", QString::fromStdString(info.name));
    o.insert("created", QString::fromStdString(info.created));
    o.insert("modified", QString::fromStdString(info.modified));
    o.insert("app_version", QString::fromStdString(info.appVersion));
    o.insert("settings", settings);
    return writeJsonAtomic(file, o);
}

}  // namespace eda::project
