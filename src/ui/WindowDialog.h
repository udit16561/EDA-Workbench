#pragma once
// Phase U: Data > Make time windows… (the window.fixed recipe step, data/transform/Windows.h).
// Picks entity, time, signals, length and stride; the OK button stays disabled, with the reason
// shown, until the spec is valid for the dataset.

#include <QDialog>

#include "core/Status.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/transform/Windows.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;

namespace eda::ui {

class WindowDialog : public QDialog {
    Q_OBJECT
public:
    // `entity`, `time`, `signals`: the detected (or project) roles used as defaults.
    WindowDialog(const data::DatasetInfo& base, const std::string& entity, const std::string& time,
                 const std::vector<std::string>& defaultSignals, QWidget* parent = nullptr);

    data::transform::WindowSpec spec() const;
    std::string datasetName() const;
    QPushButton* okButton() const { return ok_; }
    QString problem() const;

private:
    void revalidate();

    data::DatasetInfo base_;
    QComboBox* entity_ = nullptr;
    QComboBox* time_ = nullptr;
    QListWidget* signals_ = nullptr;
    QSpinBox* length_ = nullptr;
    QSpinBox* stride_ = nullptr;
    QLineEdit* name_ = nullptr;
    QLabel* problem_ = nullptr;
    QPushButton* ok_ = nullptr;
};

}  // namespace eda::ui
