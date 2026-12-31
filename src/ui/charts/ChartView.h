#pragma once
// Base of every Phase V chart (ADR-013, docs/DESIGN_SYSTEM.md):
//  * a header with the title, the sampling badge (what the chart shows: all rows, an envelope,
//    bins or a sample) and an Export menu (PNG, SVG, CSV of the data behind the chart);
//  * queries run as Interactive jobs with a generation counter: a stale result is dropped, so
//    fast zooming never piles up work; the last query→render time is kept for the perf gate.
// Concrete charts implement reload() (start a query) and renderTo()/writeCsv() for export.

#include <QWidget>

#include <QElapsedTimer>
#include <QPointer>
#include <vector>
#include <functional>
#include <map>
#include <optional>

#include "core/JobManager.h"
#include "data/catalog/DatasetCatalog.h"
#include "data/charts/ChartData.h"
#include "ui/FlowLayout.h"
#include "ui/Services.h"
#include "ui/charts/SelectionModel.h"
#include "ui/charts/ChartFormat.h"
#include "ui/theme/PlotStyle.h"

class QGridLayout;
class QContextMenuEvent;
class QLabel;
class QPushButton;
class QTextStream;
class QToolButton;
class QVBoxLayout;
class QwtPlot;

namespace eda::ui {

class ChartView : public QWidget {
    Q_OBJECT
public:
    ChartView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, const QString& title,
              QWidget* parent = nullptr);
    ~ChartView() override;

    // v1.1 T: Maximise hides the window's docks so the chart gets the whole window; again restores them.
    void setMaximised(bool on);
    // v1.1 D: in a dashboard tile: Maximise and the kind caption are hidden, the header buttons show icons
    // only, and (controlsToo) so is the controls row
    void setCompact(bool on, bool controlsToo = true);
    bool isMaximised() const { return maximised_; }
    QToolButton* maximiseButton() const { return maxBtn_; }

    const data::DatasetInfo& dataset() const { return dataset_; }
    QString badgeText() const;
    bool isBusy() const { return busy_ > 0; }
    double lastRenderMs() const { return lastMs_; }   // query + render of the last completed update
    double lastQueryMs() const { return lastQueryMs_; }  // the DuckDB part (job run time)
    double lastPaintMs() const { return lastPaintMs_; }
    double lastQueueMs() const { return lastQueueMs_; }  // waiting for a free worker  // applying the result on the GUI thread (incl. replot)
    int renders() const { return renders_; }

    // Export: PNG/SVG of the chart, CSV of the aggregate it shows.
    bool exportImage(const QString& path);
    bool exportData(const QString& path);
    // In memory, for the report (v1.0 item 6): the title, the chart as PNG bytes and the CSV text.
    virtual QString title() const;
    QByteArray pngBytes();
    // Animations jump to their end state (called before an export or a report picture).
    virtual void settle() {}
    QString csvText() const;

    virtual void reload() = 0;
    // Re-applies theme colours and the plot style (after every theme or style change); charts with
    // per-item colours extend it.
    virtual void restyle();

    // Plot style (docs/STYLE_AND_DS.md B): the chart's own style, else the project's, else the user's.
    // A chart's own style is kept per chart kind and dataset (styleKey) in the project.
    QString styleKey() const;
    const plotstyle::Look& look() const { return look_; }
    plotstyle::PlotStyle plotStyle() const;
    bool hasOwnStyle() const;
    void setPlotStyle(const std::optional<plotstyle::PlotStyle>& style);  // nullopt: use the defaults again
    // The series the chart colours, for the per-series colours (one entry: the chart has one mark colour).
    virtual QStringList seriesNames() const;
    QString legendText() const;  // what the legend shows ("" when there is none or it is hidden)

    // v1.4 S1: the Format part of Customize, on every chart. Gallery charts have their own (they override
    // these); the others get the title and subtitle, and charts drawn with Qwt also the axis titles, the y
    // range and log scale, gridlines and a constant or target line. Saved per chart kind and dataset.
    enum class FormatScope { Gallery, Plot, Basic };
    virtual FormatScope formatScope() const;
    // v1.4 S1: the kind whose default style (My styles) a new chart of this kind opens with
    virtual QString formatKind() const { return QLatin1String(metaObject()->className()); }
    virtual const ChartFormat& format() const { return viewFormat_; }
    virtual void setFormat(const ChartFormat& f);
    QToolButton* customizeButton() const { return customize_; }

    // v1.1 A4: "Explain this chart" (header button and right-click menu) and "What should I check next?":
    // the Assistant reads the aggregate the chart draws (its CSV), never rows; every number is checked
    // against it (A3). Without the Assistant the button is locked with the reason.
    void explain(bool next = false);
    bool isExplaining() const { return explaining_; }
    QToolButton* explainButton() const { return explainBtn_; }
    QWidget* explainCard() const { return explainCard_; }
    QString explanationText() const;

signals:
    void rendered();
    void styleRequested();  // the Style button: show the style panel

protected:
    // The plot to export (nullptr: the content widget is grabbed/painted instead).
    virtual QwtPlot* exportPlot() const { return nullptr; }
    // The plots the format applies to (the export plot by default; a stacked time series has several).
    virtual std::vector<QwtPlot*> formatPlots() const;
    void applyViewFormat();  // after every render and restyle
    virtual QWidget* exportWidget() const { return content_; }
    virtual bool writeCsv(QTextStream& out) const = 0;
    void contextMenuEvent(QContextMenuEvent* e) override;

    void setContent(QWidget* w);
    void setBadge(const data::charts::SamplingInfo& info);
    FlowLayout* controls() const { return controls_; }
    // Names and colours shown as the legend, where the style puts it (none: no legend).
    void setLegend(const std::vector<std::pair<QString, QColor>>& items);

    // Runs `query` on a job connection; `apply` runs on the GUI thread if still current. `failed`
    // (error text) runs instead of the message in the badge when the query failed or was cancelled.
    using Query = std::function<Status(data::Connection&, const data::ExecuteOptions&)>;
    void runQuery(const QString& name, Query query, std::function<void()> apply, std::function<void(const QString&)> failed = {});

    bool isTime(const std::string& column) const;
    std::vector<std::string> numericColumns(bool includeTime = false) const;

    Services services_;
    SelectionModel* selection_;
    data::DatasetInfo dataset_;

private:
    void updateStyle();
    void placeLegend();

    void showExplanation(const QString& text, const QString& cited, bool rejected);

    QToolButton* explainBtn_ = nullptr;
    QToolButton* maxBtn_ = nullptr;
    bool maximised_ = false;
    std::vector<QPointer<QWidget>> hiddenDocks_;
    QWidget* explainCard_ = nullptr;
    QLabel* explainText_ = nullptr;
    QLabel* explainCited_ = nullptr;
    QPushButton* nextBtn_ = nullptr;
    bool explaining_ = false;
    QLabel* title_ = nullptr;
    QString ownTitle_;
    QLabel* subtitle_ = nullptr;
    QToolButton* customize_ = nullptr;
    ChartFormat viewFormat_;
    bool formatLoaded_ = false;
    QWidget* frame_ = nullptr;  // the content and the legend
    QGridLayout* frameLayout_ = nullptr;
    QLabel* legend_ = nullptr;
    std::vector<std::pair<QString, QColor>> legendItems_;
    plotstyle::Look look_;
    QLabel* badge_ = nullptr;
    FlowLayout* controls_ = nullptr;
    QVBoxLayout* layout_ = nullptr;
    QWidget* content_ = nullptr;
    int busy_ = 0;
    std::map<QString, std::uint64_t> generation_;  // per query name: only the newest result is applied
    std::map<QString, JobId> pending_;             // v1.5 Z3: per query name, the job a newer request cancels
    double lastMs_ = -1, lastQueryMs_ = -1, lastPaintMs_ = -1, lastQueueMs_ = -1;
    int renders_ = 0;
};

}  // namespace eda::ui
