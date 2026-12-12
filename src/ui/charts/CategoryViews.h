#pragma once
// The general charts (G4): bars per category, box/violin per group, crosstab, scatter matrix,
// missing-data matrix and small multiples. They are painted by us (not Qwt), follow the theme, have
// a tooltip per mark and export like every chart (image, and the numbers as CSV). Names are always
// written next to the marks; colour only carries a size (one hue).

#include <QPointF>
#include <QRectF>

#include <string>
#include <vector>

#include "data/charts/CategoryCharts.h"
#include "ui/charts/ChartView.h"

class QCheckBox;
class QComboBox;
class QPainter;

namespace eda::ui {

class PaintedCanvas;

class PaintedChart : public ChartView {
    Q_OBJECT
public:
    virtual QString tooltipAt(const QPointF& pos) const;  // "" = nothing there (for tests and the tooltip)

signals:
    void openScatter(const QString& x, const QString& y);

protected:
    PaintedChart(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, const QString& title, QWidget* parent);
    friend class PaintedCanvas;

    struct Hit {  // a mark, or a cell, with its tooltip
        QRectF rect;
        QString text;
        int category = -1;  // v1.1 I: the category a click on it picks (cross-filtering), -1: none
    };
    // Draws into `area` and fills hits_. Only called with data.
    virtual void paintChart(QPainter& p, const QRectF& area) = 0;
    virtual bool hasData() const = 0;
    virtual void clicked(const QPointF&) {}
    virtual void hovered(const QPointF&) {}
    virtual void doubleClicked(const QPointF&) {}
    // v1.1 I zoom and pan: a drag (not a click) moves by `dx` pixels; the wheel zooms (true: used)
    virtual void dragged(double /*dx*/) {}
    virtual void dragEnded() {}
    virtual bool wheeled(const QPointF& /*pos*/, int /*delta*/) { return false; }
    // v1.1 I keyboard: Tab / arrows move between marks (false: no mark left that way), Enter picks it
    virtual bool stepMark(int /*dir*/, bool /*leaveAtEnd*/) { return false; }
    virtual void activateMark() {}
    virtual void focusLeft() {}  // the mouse moved over the chart; (-1, -1): it left

    QComboBox* columnBox(const QString& label, const char* objectName, const std::vector<std::string>& columns, const std::string& current,
                         const QString& none = {});  // `none` = text of the entry without a column
    void refresh(const data::charts::SamplingInfo& info);  // after new data: badge and repaint
    static std::string columnOf(const QComboBox* box);

    std::vector<Hit> hits_;
    Qt::KeyboardModifiers clickModifiers_;  // of the click being handled (Ctrl+click adds to a pick)

private:
    PaintedCanvas* canvas_ = nullptr;
};

class BarView : public PaintedChart {
    Q_OBJECT
public:
    BarView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, const std::string& category, const std::string& value,
            QWidget* parent = nullptr);
    void reload() override;
    QString title() const override;
    const data::charts::BarData& data() const { return data_; }

protected:
    void paintChart(QPainter& p, const QRectF& area) override;
    bool hasData() const override { return !data_.bars.empty(); }
    bool writeCsv(QTextStream& out) const override;

private:
    QComboBox* category_ = nullptr;
    QComboBox* value_ = nullptr;
    data::charts::BarData data_;
    bool mean_ = false;
};

class BoxView : public PaintedChart {
    Q_OBJECT
public:
    BoxView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, const std::string& value, const std::string& group,
            QWidget* parent = nullptr);
    void reload() override;
    QString title() const override;
    const data::charts::BoxData& data() const { return data_; }
    QCheckBox* violinBox() const { return violin_; }

protected:
    void paintChart(QPainter& p, const QRectF& area) override;
    bool hasData() const override { return !data_.boxes.empty(); }
    bool writeCsv(QTextStream& out) const override;

private:
    QComboBox* value_ = nullptr;
    QComboBox* group_ = nullptr;
    QCheckBox* violin_ = nullptr;
    data::charts::BoxData data_;
};

class CrosstabView : public PaintedChart {
    Q_OBJECT
public:
    CrosstabView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, const std::string& rows, const std::string& columns,
                 QWidget* parent = nullptr);
    void reload() override;
    QString title() const override;
    const data::charts::CrosstabData& data() const { return data_; }

protected:
    void paintChart(QPainter& p, const QRectF& area) override;
    bool hasData() const override { return !data_.rows.empty() && !data_.columns.empty(); }
    bool writeCsv(QTextStream& out) const override;

private:
    QComboBox* rows_ = nullptr;
    QComboBox* columns_ = nullptr;
    data::charts::CrosstabData data_;
};

class ScatterMatrixView : public PaintedChart {
    Q_OBJECT
public:
    ScatterMatrixView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, QWidget* parent = nullptr);
    void reload() override;
    const data::charts::ScatterMatrixData& data() const { return data_; }

protected:
    void paintChart(QPainter& p, const QRectF& area) override;
    bool hasData() const override { return data_.columns.size() >= 2 && !data_.values[0].empty(); }
    bool writeCsv(QTextStream& out) const override;
    void clicked(const QPointF& pos) override;

private:
    data::charts::ScatterMatrixData data_;
    QRectF grid_;
};

class MissingView : public PaintedChart {
    Q_OBJECT
public:
    MissingView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, QWidget* parent = nullptr);
    void reload() override;
    const data::charts::MissingData& data() const { return data_; }

protected:
    void paintChart(QPainter& p, const QRectF& area) override;
    bool hasData() const override { return data_.buckets > 0; }
    bool writeCsv(QTextStream& out) const override;

private:
    data::charts::MissingData data_;
};

class SmallMultiplesView : public PaintedChart {
    Q_OBJECT
public:
    SmallMultiplesView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, const std::string& value,
                       const std::string& group, QWidget* parent = nullptr);
    void reload() override;
    QString title() const override;
    const data::charts::SmallMultiplesData& data() const { return data_; }

protected:
    void paintChart(QPainter& p, const QRectF& area) override;
    bool hasData() const override { return !data_.panels.empty(); }
    bool writeCsv(QTextStream& out) const override;

private:
    QComboBox* value_ = nullptr;
    QComboBox* group_ = nullptr;
    std::string time_;
    data::charts::SmallMultiplesData data_;
};

// One square per day, a column per week, a block per year (GitHub style). Needs the timestamp role.
class CalendarView : public PaintedChart {
    Q_OBJECT
public:
    CalendarView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, const std::string& value, QWidget* parent = nullptr);
    void reload() override;
    QString title() const override;
    const data::charts::CalendarData& data() const { return data_; }

protected:
    void paintChart(QPainter& p, const QRectF& area) override;
    bool hasData() const override { return !data_.value.empty(); }
    bool writeCsv(QTextStream& out) const override;

private:
    QComboBox* value_ = nullptr;
    std::string time_;
    data::charts::CalendarData data_;
};

// A rose of an angle column in degrees: one wedge per sector, its length the share of the rows.
class PolarView : public PaintedChart {
    Q_OBJECT
public:
    PolarView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, const std::string& angle, QWidget* parent = nullptr);
    void reload() override;
    QString title() const override;
    QString tooltipAt(const QPointF& pos) const override;
    const data::charts::PolarData& data() const { return data_; }

protected:
    void paintChart(QPainter& p, const QRectF& area) override;
    bool hasData() const override { return data_.used > 0; }
    bool writeCsv(QTextStream& out) const override;

private:
    QComboBox* angle_ = nullptr;
    data::charts::PolarData data_;
    QPointF center_;
    double radius_ = 0;  // of the largest sector
};

}  // namespace eda::ui
