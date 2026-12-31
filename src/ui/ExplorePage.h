#pragma once

#include <QWidget>

#include <map>
#include <memory>
#include <optional>
#include <vector>

#include "data/catalog/DatasetCatalog.h"
#include "ui/Services.h"
#include "data/charts/Gallery.h"
#include "ui/charts/ChartBackend.h"

class QAction;
class QLabel;
class QPushButton;
class QScrollArea;
class QTabWidget;
class QToolButton;

namespace eda::ui {

// Explore (workflow stage 5, Phase V): charts of the current dataset in closable tabs, all linked
// through one SelectionModel. The banner shows the current selection with "Show rows in Data"
// (the grid then lists only the selected rows) and "Clear".
class EmptyState;
class DashboardView;

class AnswerPage;

class ExplorePage : public QWidget {
    Q_OBJECT
public:
    ExplorePage(Services services, SelectionModel* selection, QWidget* parent = nullptr);

    void setDataset(std::optional<data::DatasetInfo> dataset);
    const std::optional<data::DatasetInfo>& dataset() const { return dataset_; }
    // nullptr when the dataset lacks the columns the chart needs (chartPossible).
    ChartView* addChart(ChartKind kind, const std::string& x = {}, const std::string& y = {});
    // v1.1 C: a chart of the gallery; a fixed table (the Assistant's "Chart this") is drawn as it is.
    ChartView* addGallery(const data::charts::GallerySpec& spec);
    ChartView* addFixedGallery(const data::charts::GallerySpec& spec, const data::charts::GalleryTable& table, const QString& title);
    ChartView* addSlicer(const std::string& column = {});  // v1.1 I: filters every chart on the page
    void openGallery();  // "+ Chart": the chart gallery (ChartGallery.h)
    QPushButton* galleryButton() const { return gallery_; }
    bool canAdd(ChartKind kind) const;
    // After the column roles changed (settings, or the column profile arrived): which charts are
    // offered and suggested. Without a timestamp role open time-series charts are closed.
    void updateRoles();
    const std::vector<ChartAdvice>& advice() const { return advice_; }
    // The actions of "More charts"; the Charts menu shows the same ones.
    const std::map<ChartKind, QAction*>& moreActions() const { return moreActions_; }
    QAction* slicerAction() const { return slicerAction_; }
    int chartCount() const;
    ChartView* chart(int index) const;
    QTabWidget* tabs() const { return tabs_; }
    QLabel* selectionLabel() const { return selLabel_; }

    EmptyState* emptyState() const { return empty_; }
    ChartView* currentChart() const;
    // v1.1 D: Charts (tabs) or Dashboard (pages of tiles); the dashboard is saved in the project.
    DashboardView* dashboard() const { return dashboard_; }
    bool dashboardShown() const { return dashboardMode_; }
    void showDashboard(bool on);
    // v1.5 L2: the third view, Answer (the analyst: AnswerPage.h)
    // Made the first time it is asked for (opening the view): a hidden page would still be restyled on every theme switch.
    AnswerPage* answerPage();
    AnswerPage* answerPageIfMade() const { return answer_; }
    bool answerShown() const { return answerMode_; }
    void showAnswer(bool on);

signals:
    void showSelectionInGrid();
    void currentChartChanged(eda::ui::ChartView* chart);  // nullptr when no chart is open
    void chartStyleRequested(eda::ui::ChartView* chart);  // its Style button (the chart is current now)
    void sampleRequested();                               // "Try sample dataset" in the empty state
    void rolesUpdated();                                  // after updateRoles()
    void answerPageMade(eda::ui::AnswerPage* page);       // once, when the Answer page is first made

protected:
    void keyPressEvent(QKeyEvent* e) override;  // Esc clears the cross-filter

private:
    ChartView* addView(ChartView* v, const QString& label);
    void updateBanner();
    Services services_;
    SelectionModel* selection_;
    std::unique_ptr<IChartBackend> backend_;
    std::optional<data::DatasetInfo> dataset_;
    QTabWidget* tabs_ = nullptr;
    EmptyState* empty_ = nullptr;
    QLabel* selLabel_ = nullptr;
    QAction* slicerAction_ = nullptr;
    QWidget* banner_ = nullptr;
    void closeTab(int index);
    void updateEmpty();
    std::map<ChartKind, QPushButton*> addButtons_;
    std::map<ChartKind, QAction*> moreActions_;  // "More charts"
    QToolButton* more_ = nullptr;
    QPushButton* gallery_ = nullptr;
    QScrollArea* startView_ = nullptr;
    QWidget* adviceBox_ = nullptr;  // suggested charts, shown while no chart is open
    std::vector<ChartAdvice> advice_;
    DashboardView* dashboard_ = nullptr;
    QPushButton* chartsView_ = nullptr;
    QPushButton* dashView_ = nullptr;
    bool dashboardMode_ = false;
    AnswerPage* answer_ = nullptr;
    QPushButton* answerView_ = nullptr;
    bool answerMode_ = false;
};

}  // namespace eda::ui
