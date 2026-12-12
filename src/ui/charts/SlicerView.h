#pragma once
// v1.1 I: a slicer filters the whole page through the shared selection. A category column shows its
// most frequent values as a list with search (tick to keep); a time or number column shows a from/to
// range with two sliders. Clearing the selection (Esc, Clear filters) resets the slicer.

#include "data/charts/Gallery.h"
#include "ui/charts/ChartView.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QSlider;
class QStackedWidget;
class QTimer;

namespace eda::ui {

class SlicerView : public ChartView {
    Q_OBJECT
public:
    SlicerView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, const std::string& column, QWidget* parent = nullptr);

    QString title() const override;
    void reload() override;
    const std::string& column() const { return column_; }
    void setColumn(const std::string& column);
    const data::charts::SlicerValues& values() const { return values_; }

    // For tests and the keyboard: tick values, or set the range (in the column's units; epoch seconds for times).
    QListWidget* list() const { return list_; }
    QLineEdit* search() const { return search_; }
    void setRange(double lo, double hi);

signals:
    void columnChanged();  // the slicer filters by another column now

protected:
    bool writeCsv(QTextStream& out) const override;

private:
    void fill();
    void syncFromSelection();
    void applyList();
    void applyRange();
    double sliderValue(const QSlider* s) const;
    QString fmt(double v) const;

    std::string column_;
    data::charts::SlicerValues values_;
    QComboBox* columnBox_ = nullptr;
    QStackedWidget* pages_ = nullptr;
    QLineEdit* search_ = nullptr;
    QListWidget* list_ = nullptr;
    QSlider* from_ = nullptr;
    QSlider* to_ = nullptr;
    QLabel* rangeLabel_ = nullptr;
    QTimer* rangeTimer_ = nullptr;
    bool syncing_ = false;
};

}  // namespace eda::ui
