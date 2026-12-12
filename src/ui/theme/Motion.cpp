#include "ui/theme/Motion.h"

#include <QGraphicsOpacityEffect>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPropertyAnimation>
#include <QVariantAnimation>

#include "ui/Theme.h"
#include "ui/theme/Tokens.h"

namespace eda::ui::motion {

void fadeIn(QWidget* w, int ms) {
    if (!w) return;
    if (!theme::motionEnabled()) {
        w->setGraphicsEffect(nullptr);
        return;
    }
    auto* effect = new QGraphicsOpacityEffect(w);
    effect->setOpacity(0.0);
    w->setGraphicsEffect(effect);
    auto* a = new QPropertyAnimation(effect, "opacity", w);
    a->setDuration(ms);
    a->setStartValue(0.0);
    a->setEndValue(1.0);
    a->setEasingCurve(QEasingCurve::OutCubic);
    QObject::connect(a, &QPropertyAnimation::finished, w, [w] { w->setGraphicsEffect(nullptr); });
    a->start(QAbstractAnimation::DeleteWhenStopped);
}

void slide(QWidget* panel, bool open, bool horizontal, int ms) {
    if (!panel) return;
    const QByteArray prop = horizontal ? "maximumWidth" : "maximumHeight";
    const int full = horizontal ? panel->sizeHint().width() : panel->sizeHint().height();
    const int target = open ? full : 0;
    if (open) panel->setVisible(true);
    auto finish = [panel, open, prop] {
        panel->setProperty(prop, QWIDGETSIZE_MAX);
        if (!open) panel->setVisible(false);
    };
    if (!theme::motionEnabled()) {
        finish();
        return;
    }
    auto* a = new QPropertyAnimation(panel, prop, panel);
    a->setDuration(ms);
    a->setStartValue(open ? 0 : full);
    a->setEndValue(target);
    a->setEasingCurve(QEasingCurve::OutCubic);
    QObject::connect(a, &QPropertyAnimation::finished, panel, finish);
    a->start(QAbstractAnimation::DeleteWhenStopped);
}

Skeleton::Skeleton(int bars, QWidget* parent) : QWidget(parent), bars_(bars) {
    setObjectName("skeleton");
    setAttribute(Qt::WA_OpaquePaintEvent, false);
    if (theme::motionEnabled()) {
        anim_ = new QVariantAnimation(this);
        anim_->setStartValue(0.0);
        anim_->setEndValue(1.0);
        anim_->setDuration(1200);  // one sweep; slow enough to read as "loading", not as data
        anim_->setLoopCount(-1);
        connect(anim_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
            phase_ = v.toDouble();
            update();
        });
        anim_->start();
    }
}

bool Skeleton::isAnimating() const { return anim_ && anim_->state() == QAbstractAnimation::Running; }

QSize Skeleton::sizeHint() const { return {240, bars_ * (12 + theme::space::s)}; }

void Skeleton::paintEvent(QPaintEvent*) {
    const auto& t = theme::colors(isDarkTheme());
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const int h = 12, gap = theme::space::s;
    for (int i = 0; i < bars_; ++i) {
        const double w = width() * (i == bars_ - 1 ? 0.6 : 1.0);
        QRectF r(0, i * (h + gap), w, h);
        QPainterPath path;
        path.addRoundedRect(r, theme::radius::small, theme::radius::small);
        p.fillPath(path, t.elevated);
        if (anim_) {
            const double x = -0.3 * width() + phase_ * 1.6 * width();
            QLinearGradient g(x, 0, x + 0.3 * width(), 0);
            QColor hi = t.border;
            hi.setAlphaF(0.0f);
            g.setColorAt(0.0, hi);
            hi.setAlphaF(0.9f);
            g.setColorAt(0.5, hi);
            hi.setAlphaF(0.0f);
            g.setColorAt(1.0, hi);
            p.fillPath(path, g);
        }
    }
}

}  // namespace eda::ui::motion
