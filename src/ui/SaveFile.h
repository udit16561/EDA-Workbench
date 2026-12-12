#pragma once

#include <QByteArray>
#include <QString>

#include "core/Status.h"

namespace eda::ui {

// Saves a file the user asked for, completely or not at all: it is written next to the old one and then
// replaces it, so a full disk or a crash never leaves a cut-off file and never loses the old one.
Status saveFile(const QString& path, const QByteArray& bytes);

}  // namespace eda::ui
