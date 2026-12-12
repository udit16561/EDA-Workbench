#pragma once
// v1.3a: Data > Principal components… (analytics/Pca.h, the pca.scores recipe step). The user picks
// number columns (the measures are proposed, never the target) and whether they get a common scale.
// A job computes the components from all complete rows: how much of the variance each one keeps, how
// it goes with every column, and warnings. OK waits for this result and adds pc1, pc2, ... to a new
// dataset version.

#include <QDialog>
#include <QLabel>

#include "analytics/Pca.h"
#include "core/JobManager.h"
#include "ui/Services.h"

class QCheckBox;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QTimer;
class QwtPlot;
class QwtPlotCurve;
class QwtPlotHistogram;

namespace eda::ui {

class PcaDialog : public QDialog {
    Q_OBJECT
public:
    PcaDialog(Services services, const data::DatasetInfo& base, QWidget* parent = nullptr);
    ~PcaDialog() override;

    const data::DatasetInfo& base() const { return base_; }
    // The numbers of the step: the first chosen components of the result shown.
    data::transform::PcaSpec spec() const;
    std::string datasetName() const;
    QPushButton* okButton() const { return ok_; }
    QString problem() const { return problem_->text(); }
    QString summary() const { return summary_->text(); }
    QString warnings() const { return warnings_->text(); }
    // Every component as CSV: its share of the variance and its correlation with every column.
    QString csv() const;

signals:
    void exportFinished(bool ok, const QString& message);

private:
    std::vector<std::string> chosenColumns() const;
    void changed();   // other columns or scale: compute again
    void updateOk();
    void compute();
    void cancelCompute();
    void showFit();
    void exportCsv();

    Services services_;
    data::DatasetInfo base_;
    analytics::PcaFit fit_;
    QListWidget* columns_ = nullptr;
    QCheckBox* scale_ = nullptr;
    QLabel* summary_ = nullptr;
    QwtPlot* plot_ = nullptr;
    QwtPlotHistogram* bars_ = nullptr;
    QwtPlotCurve* together_ = nullptr;
    QTableWidget* table_ = nullptr;
    QLabel* warnings_ = nullptr;
    QSpinBox* components_ = nullptr;
    QLineEdit* name_ = nullptr;
    QLabel* problem_ = nullptr;
    QPushButton* export_ = nullptr;
    QPushButton* ok_ = nullptr;
    QTimer* timer_ = nullptr;
    JobId job_{};
    bool running_ = false;  // job_ is computing
    bool ready_ = false;    // fit_ belongs to the current choices
    bool valid_ = false;    // the columns can be used
    int generation_ = 0;    // answers of older jobs are ignored
};

}  // namespace eda::ui
