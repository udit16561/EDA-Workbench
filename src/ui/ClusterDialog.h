#pragma once
// v1.2 U1: Discover > Clusters… (analytics/Clusters.h, the cluster.assign recipe step). The user picks
// number columns (the measures are proposed; the target, ids and free text are not offered), the
// scaling, the method (k-means or a Gaussian mixture, both in the core app) and, when the dataset has
// a split column, whether the fit uses the train rows only (on by default). A job draws the fixed
// sample and fits every k from 2 to 12 ("Choose k": the elbow, the silhouette, for the mixture also
// BIC) and proposes one; the user can pick another. The table shows each cluster's size and centre.
// OK adds `cluster` and `cluster_distance` / `cluster_prob` to a new dataset version.
// HDBSCAN and agglomerative (Ward) run in the AI pack when the user clicks OK (the cluster.pack step):
// they are listed as locked methods without the pack. HDBSCAN finds the number of clusters itself (the
// user sets the smallest cluster); agglomerative takes k, with the k-means chart as a guide.
// v1.4 S3: DBSCAN (AI pack) shows the sorted k-distance curve of the sample instead and proposes the
// radius eps at its knee; min_samples is 2 x the number of columns unless the user sets it.

#include <QDialog>
#include <QLabel>

#include <memory>
#include <optional>

#include "analytics/Clusters.h"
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
class QTableWidget;
class QTimer;
class QwtPlot;
class QwtPlotCurve;
class QwtPlotMarker;

namespace eda::ui {

class ClusterDialog : public QDialog {
    Q_OBJECT
public:
    ClusterDialog(Services services, const data::DatasetInfo& base, QWidget* parent = nullptr);
    ~ClusterDialog() override;

    const data::DatasetInfo& base() const { return base_; }
    data::transform::ClusterSpec spec() const;
    // The AI pack's step when HDBSCAN or agglomerative is chosen and the scaling is ready; nullopt otherwise.
    std::optional<data::transform::PackClusterSpec> packSpec() const;
    QSpinBox* minSizeBox() const { return minSize_; }
    QDoubleSpinBox* epsBox() const { return eps_; }
    QSpinBox* minSamplesBox() const { return minSamples_; }
    const analytics::KDistance& kDistance() const { return kdist_; }
    bool trainOnly() const;
    std::string datasetName() const;
    QPushButton* okButton() const { return ok_; }
    QListWidget* columnList() const { return columns_; }
    QComboBox* methodBox() const { return method_; }
    QSpinBox* kBox() const { return k_; }
    QCheckBox* trainBox() const { return train_; }
    QString problem() const { return problem_->text(); }
    QString summary() const { return summary_->text(); }
    QTableWidget* table() const { return table_; }
    int suggestedK() const { return scan_.suggested; }
    // v1.2 U7 (Ask Assistant): the k the user asked for; the next scan sets it instead of the proposed one.
    void setRequestedK(int k) { requestedK_ = k; }
    bool ready() const { return ready_; }

private:
    std::vector<std::string> chosenColumns() const;
    data::transform::ClusterMethod method() const;  // the core method (k-means for the pack's, the k guide)
    bool isPack() const;
    bool isDbscan() const;
    int minSamples() const;  // the box, or 2 x the number of columns
    void minSamplesChanged();  // the k-distance curve again on the same sample
    void showKDistance();
    void changed();  // columns, scaling, method or rows changed: sample and scan again
    void kChanged(); // another k: fit again on the same sample
    void updateOk();
    void scan();
    void fitK();
    void cancelCompute();
    void showScan();
    void showFit();

    Services services_;
    data::DatasetInfo base_;
    std::string splitColumn_;  // "split" when the dataset has one
    std::shared_ptr<analytics::ClusterSample> sample_;
    analytics::KScan scan_;
    analytics::KDistance kdist_;
    int requestedK_ = 0;
    analytics::ClusterFit fit_;
    QListWidget* columns_ = nullptr;
    QComboBox* scaling_ = nullptr;
    QComboBox* method_ = nullptr;
    QCheckBox* train_ = nullptr;
    QLabel* summary_ = nullptr;
    QwtPlot* plot_ = nullptr;
    QwtPlotCurve* spread_ = nullptr;
    QwtPlotCurve* silhouette_ = nullptr;
    QwtPlotMarker* chosen_ = nullptr;
    QwtPlotCurve* kdistCurve_ = nullptr;
    QwtPlotMarker* epsLine_ = nullptr;
    QLabel* kNote_ = nullptr;
    QSpinBox* k_ = nullptr;
    QFormLayout* kRow_ = nullptr;
    QSpinBox* minSize_ = nullptr;
    QDoubleSpinBox* eps_ = nullptr;
    QSpinBox* minSamples_ = nullptr;
    QLabel* tableHint_ = nullptr;
    QTableWidget* table_ = nullptr;
    QLabel* warnings_ = nullptr;
    QLineEdit* name_ = nullptr;
    QLabel* problem_ = nullptr;
    QPushButton* ok_ = nullptr;
    QTimer* timer_ = nullptr;
    JobId job_{};
    bool running_ = false;
    bool ready_ = false;  // fit_ belongs to the current choices
    bool valid_ = false;
    int generation_ = 0;
};

}  // namespace eda::ui
