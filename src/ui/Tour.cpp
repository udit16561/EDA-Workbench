#include "ui/Tour.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>

#include "ui/theme/Tokens.h"

namespace eda::ui {

Tour::Tour(std::vector<Step> steps, QWidget* window) : QFrame(window), steps_(std::move(steps)) {
    setObjectName("card");
    setProperty("tour", true);
    setAccessibleName(tr("Tour"));
    setFocusPolicy(Qt::StrongFocus);
    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(theme::space::l, theme::space::m, theme::space::l, theme::space::m);
    l->setSpacing(theme::space::s);
    count_ = new QLabel(this);
    count_->setObjectName("muted");
    title_ = new QLabel(this);
    title_->setObjectName("cardTitle");
    title_->setWordWrap(true);
    text_ = new QLabel(this);
    text_->setObjectName("tourText");
    text_->setWordWrap(true);
    auto* buttons = new QHBoxLayout;
    skip_ = new QPushButton(tr("Skip tour"), this);
    skip_->setObjectName("tourSkip");
    skip_->setProperty("ghost", true);
    back_ = new QPushButton(tr("Back"), this);
    back_->setObjectName("tourBack");
    next_ = new QPushButton(this);
    next_->setObjectName("tourNext");
    buttons->addWidget(skip_);
    buttons->addStretch(1);
    buttons->addWidget(back_);
    buttons->addWidget(next_);
    l->addWidget(count_);
    l->addWidget(title_);
    l->addWidget(text_);
    l->addLayout(buttons);
    connect(skip_, &QPushButton::clicked, this, &Tour::end);
    connect(back_, &QPushButton::clicked, this, [this] { goTo(step_ - 1); });
    connect(next_, &QPushButton::clicked, this, [this] {
        if (step_ + 1 >= stepCount()) end();
        else goTo(step_ + 1);
    });
    window->installEventFilter(this);  // follow the window when it is resized
    setFixedWidth(std::max(320, fontMetrics().averageCharWidth() * 44));
    goTo(0);
}

void Tour::goTo(int step) {
    step_ = std::clamp(step, 0, stepCount() - 1);
    const Step& s = steps_[static_cast<std::size_t>(step_)];
    count_->setText(tr("Step %1 of %2").arg(step_ + 1).arg(stepCount()));
    title_->setText(s.title);
    text_->setText(s.text);
    back_->setVisible(step_ > 0);
    next_->setText(step_ + 1 >= stepCount() ? tr("Done") : tr("Next"));
    QFrame::show();
    raise();
    adjustSize();
    place();
    next_->setFocus();
}

void Tour::place() {
    QWidget* w = parentWidget();
    const Step& s = steps_[static_cast<std::size_t>(step_)];
    const int gap = theme::space::s;
    QPoint at((w->width() - width()) / 2, (w->height() - height()) / 2);
    if (s.target && s.target->isVisible()) {
        const QRect r(s.target->mapTo(w, QPoint(0, 0)), s.target->size());
        at = QPoint(r.center().x() - width() / 2, r.bottom() + gap);  // below the control
        if (at.y() + height() > w->height()) at.setY(r.top() - gap - height());  // or above it
        if (r.left() > w->width() / 2 && r.height() > w->height() / 3) at = QPoint(r.left() - gap - width(), r.top() + gap);  // a dock: beside it
    }
    at.setX(std::clamp(at.x(), gap, std::max(gap, w->width() - width() - gap)));
    at.setY(std::clamp(at.y(), gap, std::max(gap, w->height() - height() - gap)));
    move(at);
}

void Tour::end() {
    parentWidget()->removeEventFilter(this);
    hide();
    emit finished();
    deleteLater();
}

bool Tour::eventFilter(QObject* o, QEvent* e) {
    if (o == parentWidget() && (e->type() == QEvent::Resize || e->type() == QEvent::LayoutRequest)) place();
    return QFrame::eventFilter(o, e);
}

void Tour::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Escape) {
        end();
        return;
    }
    QFrame::keyPressEvent(e);
}

}  // namespace eda::ui
