#include "ui/CommandPalette.h"

#include <QAction>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMainWindow>
#include <QMap>
#include <QMenu>
#include <QMenuBar>
#include <QMetaObject>
#include <QSet>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWidgetAction>

namespace eda::ui {

namespace {
constexpr int kIndexRole = Qt::UserRole + 1;
const QString kSep = QStringLiteral(" › ");

// "&File" → "File", "Save && close" → "Save & close".
QString plain(QString text) {
    text.replace(QStringLiteral("&&"), QStringLiteral("\x01"));
    text.remove(QLatin1Char('&'));
    text.replace(QLatin1Char('\x01'), QLatin1Char('&'));
    return text.trimmed();
}

void collectMenu(const QString& prefix, QMenu* menu, QList<CommandPalette::Command>& out, QSet<QAction*>& seen);

void collectAction(const QString& prefix, QAction* a, QList<CommandPalette::Command>& out, QSet<QAction*>& seen) {
    if (!a || a->isSeparator() || seen.contains(a)) return;
    if (a->objectName() == QLatin1String(CommandPalette::kExcludeName)) return;
    seen.insert(a);
    if (QMenu* sub = a->menu()) {
        collectMenu(prefix + plain(a->text()) + kSep, sub, out, seen);
        return;
    }
    if (auto* wa = qobject_cast<QWidgetAction*>(a)) {
        // A tool button placed on a toolbar: list its menu (Import → as table / link in place).
        if (auto* btn = qobject_cast<QToolButton*>(wa->defaultWidget()); btn && btn->menu())
            collectMenu(prefix + plain(btn->text()) + kSep, btn->menu(), out, seen);
        return;
    }
    const QString text = plain(a->text());
    if (text.isEmpty()) return;
    out.push_back({a, prefix + text});
}

void collectMenu(const QString& prefix, QMenu* menu, QList<CommandPalette::Command>& out, QSet<QAction*>& seen) {
    for (QAction* a : menu->actions()) collectAction(prefix, a, out, seen);
}
}  // namespace

QList<CommandPalette::Command> CommandPalette::collect(QMainWindow* window) {
    QList<Command> out;
    QSet<QAction*> seen;
    if (!window) return out;
    for (QAction* top : window->menuBar()->actions()) collectAction(QString(), top, out, seen);
    for (QToolBar* bar : window->findChildren<QToolBar*>()) {
        // Toolbars inside workspace pages are named after their page tab when the bar has no title.
        QString prefix = plain(bar->windowTitle());
        if (prefix.isEmpty()) prefix = plain(bar->parentWidget() ? bar->parentWidget()->windowTitle() : QString());
        if (prefix.isEmpty()) prefix = tr("Toolbar");
        for (QAction* a : bar->actions()) collectAction(prefix + kSep, a, out, seen);
    }
    return out;
}

CommandPalette::CommandPalette(QMainWindow* window) : QDialog(window), window_(window) {
    setObjectName("commandPalette");
    setWindowTitle(tr("Command palette"));
    resize(560, 380);
    search_ = new QLineEdit(this);
    search_->setObjectName("commandPaletteSearch");
    search_->setPlaceholderText(tr("Type a command… (Enter runs it, Esc closes)"));
    search_->setClearButtonEnabled(true);
    search_->installEventFilter(this);
    list_ = new QTreeWidget(this);
    list_->setObjectName("commandPaletteList");
    list_->setColumnCount(2);
    list_->setHeaderLabels({tr("Command"), tr("Shortcut")});
    list_->setRootIsDecorated(false);
    list_->setUniformRowHeights(true);
    list_->header()->setStretchLastSection(false);
    list_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    list_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->addWidget(search_);
    layout->addWidget(list_);
    connect(search_, &QLineEdit::textChanged, this, &CommandPalette::setFilter);
    connect(search_, &QLineEdit::returnPressed, this, &CommandPalette::triggerCurrent);
    connect(list_, &QTreeWidget::itemActivated, this, [this] { triggerCurrent(); });
}

void CommandPalette::showPalette() {
    commands_ = collect(window_);
    search_->blockSignals(true);
    search_->clear();
    search_->blockSignals(false);
    rebuild();
    if (window_) {
        const QRect r = window_->geometry();
        move(r.x() + (r.width() - width()) / 2, r.y() + 60);
    }
    show();
    raise();
    activateWindow();
    search_->setFocus();
}

// v1.4 S6: other words for a feature; a search word matches a command whose path holds the word or one of these.
static const QMap<QString, QStringList>& synonyms() {
    static const QMap<QString, QStringList> m = [] {
        QMap<QString, QStringList> r;
        const auto add = [&r](const QStringList& words, const QStringList& alts) {
            for (const QString& w : words) r[w] = alts;
        };
        add({"cluster", "clusters", "clustering", "dbscan", "hdbscan", "kmeans", "k-means", "segment", "segments", "similar"}, {"groups", "cluster"});
        add({"theme", "themes", "dark", "light", "glass", "colour", "colours", "color", "colors", "font"}, {"appearance", "theme"});
        add({"trend", "trends", "forecast", "moving", "average", "seasonal"}, {"trend", "time series"});
        add({"outlier", "outliers", "anomaly", "anomalies", "unusual"}, {"unusual", "anomal"});
        add({"quality", "clean", "cleaning", "missing", "duplicates"}, {"quality", "check", "clean"});
        add({"dashboard", "tiles"}, {"dashboard", "explore"});
        add({"test", "tests", "hypothesis", "anova", "t-test", "significance"}, {"statistics", "test"});
        add({"chat", "question", "ask", "ai", "llm"}, {"assistant", "ask"});
        add({"model", "predict", "prediction", "ml", "train"}, {"advisor", "model"});
        add({"typo", "typos", "encoding", "mojibake", "spaces"}, {"text health"});
        add({"load", "open", "csv", "excel", "parquet"}, {"import", "open"});
        add({"demo", "example", "samples"}, {"sample"});
        add({"tour", "guide", "onboarding"}, {"tour"});
        return r;
    }();
    return m;
}

static bool pathMatches(const QString& path, const QString& term) {
    if (path.contains(term, Qt::CaseInsensitive)) return true;
    for (const QString& alt : synonyms().value(term.toLower()))
        if (path.contains(alt, Qt::CaseInsensitive)) return true;
    return false;
}

void CommandPalette::rebuild() {
    list_->clear();
    const QStringList terms = search_->text().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    for (int i = 0; i < commands_.size(); ++i) {
        const Command& c = commands_[i];
        if (!c.action) continue;
        bool match = true;
        for (const QString& t : terms) match = match && pathMatches(c.path, t);
        if (!match) continue;
        QString label = c.path;
        if (c.action->isCheckable()) label = (c.action->isChecked() ? QStringLiteral("☑ ") : QStringLiteral("☐ ")) + label;
        auto* item = new QTreeWidgetItem(list_, {label, c.action->shortcut().toString(QKeySequence::NativeText)});
        item->setData(0, kIndexRole, i);
        QString tip = c.action->toolTip();
        if (!c.action->isEnabled()) {
            item->setFlags(item->flags() & ~Qt::ItemIsEnabled);
            tip = tr("Not available right now.");
        }
        item->setToolTip(0, tip);
    }
    for (int i = 0; i < list_->topLevelItemCount(); ++i) {
        if (list_->topLevelItem(i)->flags() & Qt::ItemIsEnabled) {
            list_->setCurrentItem(list_->topLevelItem(i));
            break;
        }
    }
}

void CommandPalette::setFilter(const QString& text) {
    if (search_->text() != text) search_->setText(text);  // re-enters via textChanged
    else rebuild();
}

QStringList CommandPalette::visiblePaths() const {
    QStringList out;
    for (int i = 0; i < list_->topLevelItemCount(); ++i)
        out << commands_[list_->topLevelItem(i)->data(0, kIndexRole).toInt()].path;
    return out;
}

bool CommandPalette::triggerCurrent() {
    QTreeWidgetItem* item = list_->currentItem();
    if (!item || !(item->flags() & Qt::ItemIsEnabled)) return false;
    QPointer<QAction> action = commands_[item->data(0, kIndexRole).toInt()].action;
    if (!action || !action->isEnabled()) return false;
    accept();
    // Queued, so a command that opens a modal dialog starts after the palette has closed.
    QMetaObject::invokeMethod(action.data(), &QAction::trigger, Qt::QueuedConnection);
    return true;
}

bool CommandPalette::eventFilter(QObject* watched, QEvent* event) {
    // Up/Down/PageUp/PageDown in the search field move the selection in the list.
    if (watched == search_ && event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent*>(event)->key();
        if (key == Qt::Key_Up || key == Qt::Key_Down || key == Qt::Key_PageUp || key == Qt::Key_PageDown) {
            QKeyEvent copy(QEvent::KeyPress, key, Qt::NoModifier);
            QCoreApplication::sendEvent(list_, &copy);
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

}  // namespace eda::ui
