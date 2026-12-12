#include "project/ProjectLock.h"

#include <QDir>
#include <QFile>
#include <QLockFile>
#include <QRegularExpression>
#include <QSysInfo>

#include "project/JsonIo.h"
#include "project/ProjectFormat.h"

namespace eda::project {
namespace fs = std::filesystem;
using namespace detail;

namespace {

constexpr const char* kLockFile = "project.lock";

// QSaveFile writes to "<name>.<6 letters>" and then renames it; a killed save leaves that file behind. Only
// the project's own files, and only while the project is locked: nobody else is saving. A file of the user such
// as recipe.json.backup must never match, so the letters have to look random (a capital after the first letter
// and a small one). A few real leftovers do not match and stay; they do no harm.
void removeCutOffSaves(const fs::path& dir) {
    static const QRegularExpression name(QStringLiteral("^(project|recipe|sources|statistics)\\.json\\.(?=[A-Za-z]+[A-Z])(?=[A-Za-z]*[a-z])[A-Za-z]{6}$"));
    const QDir d(qpath(dir));
    for (const QString& f : d.entryList(QDir::Files))
        if (name.match(f).hasMatch()) QFile::remove(d.filePath(f));
}

}  // namespace

ProjectLock::ProjectLock() = default;
ProjectLock::~ProjectLock() = default;

Result<std::unique_ptr<ProjectLock>> ProjectLock::acquire(const fs::path& projectDir) {
    std::unique_ptr<ProjectLock> lock(new ProjectLock());
    lock->dir_ = projectDir;
    if (!looksLikeProject(projectDir)) return lock;  // opening it gives the error; no file is put into another folder
    lock->file_ = std::make_unique<QLockFile>(qpath(projectDir / kLockFile));
    lock->file_->setStaleLockTime(0);  // never by age, only when its program no longer runs on this PC
    if (lock->file_->tryLock(0)) {
        removeCutOffSaves(projectDir);
        return lock;
    }
    if (lock->file_->error() != QLockFile::LockFailedError) {  // a read-only folder
        lock->file_.reset();
        return lock;
    }
    qint64 pid = 0;
    QString host, app;
    const bool known = lock->file_->getLockInfo(&pid, &host, &app);
    const std::string name = u8(projectDir.filename());
    if (known && !host.isEmpty() && host.compare(QSysInfo::machineHostName(), Qt::CaseInsensitive) != 0)
        return Status{ErrorCode::IoError, name + " is open on the computer " + host.toStdString() +
                                              ". Close it there first. If it is not open there any more, delete the file " + kLockFile +
                                              " in the project folder and try again."};
    return Status{ErrorCode::IoError, name + " is already open in another EDA Workbench window" +
                                          (known ? " (process " + std::to_string(pid) + ")" : std::string()) + ". Close it there first."};
}

bool ProjectLock::isFor(const fs::path& projectDir) const {
    std::error_code ec;
    return dir_ == projectDir || fs::equivalent(dir_, projectDir, ec);
}

}  // namespace eda::project
