#pragma once
// v1.2 U3: Discover > Map… A 2-D map of the rows from the chosen number columns: PCA in the core app (the
// pca.scores step with two components, pc1 and pc2), UMAP or t-SNE in the AI pack (the map.pack step,
// map_x and map_y; listed locked without it). For the pack's methods a job fits the robust scaling
// (median, MAD; on the train rows when the dataset has a split column and the box is on) and the worker
// makes the map when the rows are added. For PCA the job fits the components and shows how much of the
// spread the map keeps.

#include <QDialog>
#include <QLabel>

#include <memory>
#include <optional>

#include "analytics/Anomalies.h"
#include "analytics/Pca.h"
#include "data/transform/Maps.h"
#include "core/JobManager.h"
#include "ui/Services.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class QTimer;

namespace eda::ui {

class MapDialog : public QDialog {
    Q_OBJECT
public:
    MapDialog(Services services, const data::DatasetInfo& base, QWidget* parent = nullptr);
    ~MapDialog() override;

    const data::DatasetInfo& base() const { return base_; }
    bool isPack() const;
    // PCA: the pca.scores step's numbers (two components) once fitted.
    std::optional<data::transform::PcaSpec> pcaSpec() const;
    // UMAP / t-SNE: the map.pack step once the scaling is fitted.
    std::optional<data::transform::PackMapSpec> packSpec() const;
    std::string datasetName() const;
    QPushButton* okButton() const { return ok_; }
    QListWidget* columnList() const { return columns_; }
    QComboBox* methodBox() const { return method_; }
    QCheckBox* trainBox() const { return train_; }
    QString problem() const { return problem_->text(); }
    QString summary() const { return summary_->text(); }
    bool ready() const { return ready_; }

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
    analytics::PcaFit pca_;
    analytics::AnomalyFit scaling_;  // the pack's methods: the robust scaling of the rows
    QListWidget* columns_ = nullptr;
    QComboBox* method_ = nullptr;
    QFormLayout* opts_ = nullptr;
    QSpinBox* neighbors_ = nullptr;
    QDoubleSpinBox* perplexity_ = nullptr;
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
