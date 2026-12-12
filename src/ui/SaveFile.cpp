#include "ui/SaveFile.h"

#include <QDir>
#include <QSaveFile>

namespace eda::ui {

Status saveFile(const QString& path, const QByteArray& bytes) {
    QSaveFile f(path);
    if (f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size() && f.commit()) return Status::ok();
    return {ErrorCode::IoError, "could not save " + QDir::toNativeSeparators(path).toStdString() + ": " + f.errorString().toStdString() +
                                    " (is the disk full, or the file open in another program?)"};
}

}  // namespace eda::ui
