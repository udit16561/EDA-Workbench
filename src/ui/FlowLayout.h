#pragma once
// A row of widgets that continues on the next line when it does not fit, so a panel never gets wider
// than its space (larger fonts, longer button texts).

#include <QLayout>
#include <QList>

#include <algorithm>

namespace eda::ui {

class FlowLayout : public QLayout {
public:
    explicit FlowLayout(int spacing) { setSpacing(spacing); }
    ~FlowLayout() override;

    void addItem(QLayoutItem* item) override { items_.append(item); }
    void insertWidget(int index, QWidget* w) {  // v1.4 S1: the chart type box goes first
        addChildWidget(w);
        items_.insert(std::clamp(index, 0, int(items_.size())), new QWidgetItem(w));
        invalidate();
    }
    int count() const override { return int(items_.size()); }
    QLayoutItem* itemAt(int index) const override { return items_.value(index); }
    QLayoutItem* takeAt(int index) override { return index >= 0 && index < items_.size() ? items_.takeAt(index) : nullptr; }
    Qt::Orientations expandingDirections() const override { return {}; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override { return place(QRect(0, 0, width, 0), false); }
    QSize sizeHint() const override { return minimumSize(); }
    QSize minimumSize() const override;  // the widest widget
    void setGeometry(const QRect& rect) override;

private:
    int place(const QRect& rect, bool apply) const;  // returns the height
    QList<QLayoutItem*> items_;
};

}  // namespace eda::ui
