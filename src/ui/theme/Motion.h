#pragma once
// Motion helpers (docs/DESIGN_SYSTEM.md "Motion"): QPropertyAnimation, 120-200 ms, ease-out.
// Every helper is a no-op (the end state is applied at once) when theme::motionEnabled() is false,
// i.e. when Windows "Show animations in Windows" is off. Data points are never animated; no blur.

#include <QWidget>

class QVariantAnimation;

namespace eda::ui::motion {

// Fades a widget in (card fade-in). The opacity effect is removed when the animation ends, so a
// static widget costs nothing.
void fadeIn(QWidget* w, int ms = 160);
// Slides a panel open/closed by animating its maximum height (or width when `horizontal`).
void slide(QWidget* panel, bool open, bool horizontal = false, int ms = 160);

// Placeholder shown while a query runs: rounded bars with a moving highlight (static when motion
// is off). Replace it with the real content when the result arrives.
class Skeleton : public QWidget {
    Q_OBJECT
public:
    explicit Skeleton(int bars = 3, QWidget* parent = nullptr);
    bool isAnimating() const;
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent*) override;

private:
    int bars_;
    double phase_ = 0.0;
    QVariantAnimation* anim_ = nullptr;
};

}  // namespace eda::ui::motion
