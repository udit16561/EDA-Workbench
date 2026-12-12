#pragma once

#include <QWidget>

#include <map>

#include "data/catalog/DatasetCatalog.h"
#include "data/catalog/Overview.h"
#include "ui/Services.h"

class QGridLayout;
class QLabel;
class QFrame;
class QScrollArea;

namespace eda::ui {

// Per-column completeness as a row of small cells (lightness ramp of the primary colour, so it is
// readable without colour vision); the tooltip names the column and its share.
class CompletenessStrip : public QWidget {
    Q_OBJECT
public:
    explicit CompletenessStrip(QWidget* parent = nullptr);
    void setData(std::vector<std::string> columns, std::vector<double> completeness);
    int cellCount() const { return int(values_.size()); }
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent*) override;
    bool event(QEvent* e) override;

private:
    int cellAt(const QPoint& p) const;
    std::vector<std::string> columns_;
    std::vector<double> values_;
};

// Overview page (docs/DESIGN_SYSTEM.md): a bento grid with one tile per dataset. The numbers come
// from one aggregate DuckDB query per dataset, run as a job; a skeleton shows meanwhile.
class AuditPanel;
class EmptyState;

class OverviewPage : public QWidget {
    Q_OBJECT
public:
    explicit OverviewPage(Services services, QWidget* parent = nullptr);

    void addDataset(const data::DatasetInfo& info);
    void removeDataset(int id);
    int tileCount() const { return int(tiles_.size()); }
    bool isBusy() const { return pending_ > 0; }
    QFrame* tile(int datasetId) const;
    AuditPanel* auditPanel() const { return audit_; }

signals:
    void sampleRequested();          // "Try sample dataset" in the empty state
    void openChecks(int datasetId);  // "See data checks" on a tile
    void openDataset(int datasetId);

protected:
    void resizeEvent(QResizeEvent* e) override;

private:
    struct Tile {
        QFrame* frame = nullptr;
        QWidget* skeleton = nullptr;
    };
    void fill(int id, const data::DatasetInfo& info, const data::DatasetOverview& ov);
    void relayout();

    Services services_;
    QGridLayout* grid_ = nullptr;
    EmptyState* empty_ = nullptr;
    std::map<int, Tile> tiles_;
    int pending_ = 0;
    int columns_ = 0;  // bento columns for the current width
    QScrollArea* scroll_ = nullptr;
    AuditPanel* audit_ = nullptr;
};

}  // namespace eda::ui
