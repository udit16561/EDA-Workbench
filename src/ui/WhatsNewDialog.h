#pragma once
// v1.4 S0: one screen of what is new, with where each thing lives. Shown once after an upgrade
// (the version stored in the layout file differs from the running one) and from Help > What's new.

#include <QDialog>
#include <QString>

namespace eda::ui {

class WhatsNewDialog : public QDialog {
    Q_OBJECT
public:
    explicit WhatsNewDialog(const QString& version, QWidget* parent = nullptr);
    bool tourRequested() const { return tour_; }

private:
    bool tour_ = false;
};

// True when this start follows an upgrade: an earlier version (or a finished tour, from before the
// version was stored) is in the layout file and differs from `version`. Stores `version` either way.
bool isFirstStartOfNewVersion(const QString& layoutFile, const QString& version, const QString& tourDoneKey);

}  // namespace eda::ui
