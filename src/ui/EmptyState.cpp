#include "ui/EmptyState.h"

#include <QLabel>
#include <QPushButton>
#include <QStyle>
#include <QVBoxLayout>

#include "ui/Icons.h"
#include "ui/Theme.h"
#include "ui/theme/Tokens.h"

namespace eda::ui {

EmptyState::EmptyState(const QString& icon, const QString& text, QWidget* parent) : QWidget(parent), iconName_(icon) {
    setObjectName("emptyState");
    icon_ = new QLabel(this);
    icon_->setAlignment(Qt::AlignCenter);
    text_ = new QLabel(text, this);
    text_->setObjectName("emptyText");
    text_->setAlignment(Qt::AlignCenter);
    text_->setWordWrap(true);

    button_ = new QPushButton(this);
    button_->setObjectName("emptyAction");
    button_->hide();
    connect(button_, &QPushButton::clicked, this, &EmptyState::actionTriggered);
    tileLink_ = new QPushButton(this);
    tileLink_->setObjectName("emptyTileLink");
    tileLink_->setProperty("ghost", true);
    tileLink_->hide();
    connect(tileLink_, &QPushButton::clicked, this, [this] { emit tiles().requested(tile_); });

    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(theme::space::l, theme::space::xl, theme::space::l, theme::space::xl);
    l->setSpacing(theme::space::s);
    l->addStretch(1);
    l->addWidget(icon_, 0, Qt::AlignHCenter);
    l->addWidget(text_);  // full width, centred text: an aligned word-wrapped label gets a too-narrow width
    l->addSpacing(theme::space::xs);
    l->addWidget(button_, 0, Qt::AlignHCenter);
    l->addWidget(tileLink_, 0, Qt::AlignHCenter);
    l->addStretch(2);

    const auto paintIcon = [this] {
        const QColor muted = theme::colors(isDarkTheme()).muted;
        icon_->setPixmap(icons::get(iconName_, muted).pixmap(32, 32));
    };
    paintIcon();
    connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, this, paintIcon);
}

void EmptyState::setText(const QString& text) { text_->setText(text); }
QString EmptyState::text() const { return text_->text(); }

void EmptyState::setAction(const QString& label, bool primary) {
    button_->setText(label);
    button_->setVisible(!label.isEmpty());
    button_->setProperty("primary", primary);
    button_->style()->unpolish(button_);
    button_->style()->polish(button_);
}

}  // namespace eda::ui

namespace eda::ui {

EmptyStateTiles& EmptyState::tiles() {
    static EmptyStateTiles t;
    return t;
}

void EmptyState::setTile(const QString& tileId, const QString& label) {
    tile_ = tileId;
    tileLink_->setText(label.isEmpty() ? tr("See it with a sample") : label);
    tileLink_->setToolTip(tr("Loads a built-in sample and opens this feature"));
    tileLink_->setVisible(!tileId.isEmpty());
}

}  // namespace eda::ui
