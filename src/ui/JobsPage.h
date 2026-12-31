#pragma once

#include <QWidget>

#include "core/JobManager.h"
#include "ui/Services.h"

class QTableView;

namespace eda::ui {

class JobListModel;

// Background jobs (progress, cancellation, timings), shown in the main window's Jobs dock. The
// structured log is the Log dock (Panels.h); environment and checks are in Help → Diagnostics.
class JobsPage : public QWidget {
    Q_OBJECT
public:
    explicit JobsPage(Services services, QWidget* parent = nullptr);

private:
    void cancelSelected();
    void togglePauseSelected();
    Services services_;
    JobListModel* model_ = nullptr;
    QTableView* table_ = nullptr;
};

}  // namespace eda::ui
