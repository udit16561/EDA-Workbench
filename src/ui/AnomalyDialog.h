#pragma once
// v1.2 U2: Discover > Anomalies… (analytics/Anomalies.h, the anomaly.assign and anomaly.pack recipe
// steps). The user picks number columns (the measures are proposed; the target, ids and free text are
// not offered), the method (robust z and Mahalanobis in the core app; Isolation Forest and Local
// Outlier Factor in the AI pack, listed locked without it), the share of rows to flag (default 1%) and,
// when the dataset has a split column, whether the fit uses the train rows only (on by default). A job
// fits the core method (for the pack's methods: the robust scaling) and shows how many rows it flags.
// OK adds `anomaly_score` and `is_anomaly` to a new dataset version.

#include <QDialog>
#include <QLabel>

#include <memory>
#include <optional>

#include "analytics/Anomalies.h"
#include "core/JobManager.h"
#include "ui/Services.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLineEdit;
class QListWidget;
class QPushButton;
class QTimer;

namespace eda::ui {

class AnomalyDialog : public QDialog {
    Q_OBJECT
public:
    AnomalyDialog(Services services, const data::DatasetInfo& base, QWidget* parent = nullptr);
    ~AnomalyDialog() override;

    const data::DatasetInfo& base() const { return base_; }
    // The core step's numbers (robust z or Mahalanobis) once fitted; the pack's step when one of its
    // methods is chosen (nullopt otherwise).
    data::transform::AnomalySpec spec() const { return fit_.spec; }
    std::optional<data::transform::PackAnomalySpec> packSpec() const;
    bool isPack() const;
    bool trainOnly() const { return fit_.trainOnly; }
    std::string datasetName() const;
    QPushButton* okButton() const { return ok_; }
    QListWidget* columnList() const { return columns_; }
    QComboBox* methodBox() const { return method_; }
    QDoubleSpinBox* shareBox() const { return share_; }
    QCheckBox* trainBox() const { return train_; }
    QString problem() const { return problem_->text(); }
    QString summary() const { return summary_->text(); }
    bool ready() const { return ready_; }
    const analytics::AnomalyFit& fit() const { return fit_; }

private:
    std::vector<std::string> chosenColumns() const;
    void changed();
    void updateOk();
    void compute();
    void cancelCompute();
    void showFit();

    Services services_;
    data::DatasetInfo base_;
    std::string splitColumn_;
    analytics::AnomalyFit fit_;
    QListWidget* columns_ = nullptr;
    QComboBox* method_ = nullptr;
    QDoubleSpinBox* share_ = nullptr;
    QCheckBox* train_ = nullptr;
    QLabel* methodNote_ = nullptr;
    QLabel* summary_ = nullptr;
    QLabel* warnings_ = nullptr;
    QLineEdit* name_ = nullptr;
    QLabel* problem_ = nullptr;
    QPushButton* ok_ = nullptr;
    QTimer* timer_ = nullptr;
    JobId job_{};
    bool running_ = false;
    bool ready_ = false;
    bool valid_ = false;
    int generation_ = 0;
};

}  // namespace eda::ui
