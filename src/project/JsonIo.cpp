#include "project/JsonIo.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>

#include <chrono>
#include <cmath>
#include <thread>

namespace eda::project::detail {
namespace fs = std::filesystem;

QString qpath(const fs::path& p) { return QString::fromStdU16String(p.u16string()); }
std::string u8(const fs::path& p) {
    const auto s = p.u8string();
    return {s.begin(), s.end()};
}

std::string nowUtc() {
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString();
}

bool isIsoDate(const QString& s) { return QDateTime::fromString(s, Qt::ISODate).isValid(); }

Status writeJsonAtomic(const fs::path& file, const QJsonObject& obj) {
    // QSaveFile replaces a read-only file on Windows without complaint; a read-only
    // project file is the user's choice, so refuse instead.
    const QFileInfo fi(qpath(file));
    if (fi.exists() && !fi.isWritable()) return {ErrorCode::IoError, "file is read-only: " + u8(file)};
    const QByteArray bytes = QJsonDocument(obj).toJson(QJsonDocument::Indented);
    // Sync clients and virus scanners hold a file open for a moment, and then it cannot be replaced: only
    // that last step is tried again, for about a second (the caller may be the GUI thread). The limit is the
    // time, not a number of tries: on a busy disk each try can take half a second.
    const auto giveUp = std::chrono::steady_clock::now() + std::chrono::milliseconds(900);
    for (;;) {
        QSaveFile f(qpath(file));
        if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size()) {
            return {ErrorCode::IoError, "cannot write " + u8(file) + ": " + f.errorString().toStdString()};
        }
        if (f.commit()) return Status::ok();
        if (std::chrono::steady_clock::now() >= giveUp) {
            return {ErrorCode::IoError, "cannot write " + u8(file) + ": " + f.errorString().toStdString() +
                                            " Another program may have the file open; try again."};
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

Result<QJsonObject> readJsonObject(const fs::path& file) {
    QFile f(qpath(file));
    if (!f.exists()) return Status{ErrorCode::NotFound, u8(file.filename()) + " is missing"};
    if (!f.open(QIODevice::ReadOnly)) {
        return Status{ErrorCode::IoError, "cannot read " + u8(file) + ": " + f.errorString().toStdString()};
    }
    constexpr qint64 kMaxBytes = 64ll << 20;  // these files are a few KB; with many labelled rows a few MB
    if (f.size() > kMaxBytes) return Status{ErrorCode::InvalidArgument, u8(file.filename()) + " is too large for a project file"};
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError) {
        return Status{ErrorCode::InvalidArgument, u8(file.filename()) + " is not valid JSON: " +
                                                      err.errorString().toStdString() + " at offset " +
                                                      std::to_string(err.offset)};
    }
    if (!doc.isObject()) return Status{ErrorCode::InvalidArgument, u8(file.filename()) + " is not a JSON object"};
    return doc.object();
}

// schema_version must be a whole number (JSON has only doubles).
Result<int> readSchemaVersion(const QJsonObject& o, const char* file) {
    const QJsonValue v = o.value("schema_version");
    if (!v.isDouble() || std::floor(v.toDouble()) != v.toDouble()) {
        return Status{ErrorCode::InvalidArgument, std::string(file) + ": schema_version must be a whole number"};
    }
    return v.toInt();
}

}  // namespace eda::project::detail
