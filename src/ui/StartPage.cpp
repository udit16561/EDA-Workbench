#include "ui/StartPage.h"

#include <QAction>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QThreadPool>
#include <QVBoxLayout>

#include "project/ProjectSession.h"
#include "ui/EmptyState.h"
#include "ui/Icons.h"
#include "ui/Theme.h"
#include "ui/theme/Tokens.h"

namespace eda::ui {

namespace {
QPushButton* actionButton(QAction* a, const QString& objectName, QWidget* parent) {
    auto* b = new QPushButton(a->text().remove(QLatin1Char('&')).remove(QStringLiteral("…")), parent);
    b->setObjectName(objectName);
    b->setToolTip(a->toolTip());
    b->setEnabled(a->isEnabled());
    QObject::connect(a, &QAction::enabledChanged, b, &QPushButton::setEnabled);
    QObject::connect(b, &QPushButton::clicked, a, &QAction::trigger);
    return b;
}

QLabel* muted(const QString& text, QWidget* parent) {
    auto* l = new QLabel(text, parent);
    l->setObjectName("cardText");
    l->setWordWrap(true);
    return l;
}
}  // namespace

StartPage::StartPage(const Actions& actions, QWidget* parent) : QWidget(parent), actions_(actions) {
    setObjectName("startPage");
    auto* content = new QWidget;
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(48, 40, 48, 32);
    layout->setSpacing(theme::space::m);

    auto* title = new QLabel(tr("Explore your data"), content);
    title->setObjectName("heroTitle");
    auto* subtitle = new QLabel(tr("Import tables or texts, check their quality and find patterns. Everything stays on this PC."), content);
    subtitle->setObjectName("heroSubtitle");
    layout->addWidget(title);
    layout->addWidget(subtitle);
    layout->addSpacing(theme::space::s);

    // ---- three action cards
    auto* cards = new QHBoxLayout;
    cards->setSpacing(theme::space::m);
    {
        QFrame* c = actionCard("file-up", tr("Import data"), tr("Tables (CSV, Excel, Parquet, JSON, database files) or documents (Word, PDF). You can also drop files on the window."));
        auto* cl = static_cast<QVBoxLayout*>(c->layout());
        copy_ = new QRadioButton(tr("Copy into project"), c);
        copy_->setObjectName("start.mode.copy");
        copy_->setChecked(true);
        link_ = new QRadioButton(tr("Read original file (no copy)"), c);
        link_->setObjectName("start.mode.link");
        cl->addWidget(copy_);
        cl->addWidget(muted(tr("Fast to explore; the original file is never changed."), c));
        cl->addWidget(link_);
        cl->addWidget(muted(tr("Saves disk space; slower, because the file is read every time."), c));
        cl->addStretch(1);
        auto* b = new QPushButton(tr("Import data"), c);
        b->setObjectName("start.import");
        b->setProperty("primary", true);  // the page's one primary button
        b->setToolTip(tr("Choose files to import"));
        connect(b, &QPushButton::clicked, this, [this] {
            QAction* a = copy_->isChecked() ? actions_.importCopy : actions_.importLink;
            if (a) a->trigger();
        });
        // the option changes what the button does; its tooltip says so
        const auto describe = [this, b] {
            b->setToolTip(copy_->isChecked() ? tr("Choose files; a copy goes into the project") : tr("Choose files; they are read where they are"));
        };
        connect(copy_, &QRadioButton::toggled, b, describe);
        connect(link_, &QRadioButton::toggled, b, describe);
        cl->addWidget(b, 0, Qt::AlignLeft);
        cards->addWidget(c, 1);
    }
    {
        QFrame* c = actionCard("table", tr("Try sample dataset"), tr("A table, a time series or support texts. Generated data with a few realistic problems to find."));
        auto* cl = static_cast<QVBoxLayout*>(c->layout());
        cl->addStretch(1);
        if (actions_.sample) cl->addWidget(actionButton(actions_.sample, "start.action.sample", c), 0, Qt::AlignLeft);
        cards->addWidget(c, 1);
    }
    {
        QFrame* c = actionCard("folder-open", tr("Open project"), tr("A project keeps your imports and decisions and replays them when you open it."));
        auto* cl = static_cast<QVBoxLayout*>(c->layout());
        cl->addStretch(1);
        auto* row = new QHBoxLayout;
        if (actions_.openProject) row->addWidget(actionButton(actions_.openProject, "start.action.project.open", c));
        if (actions_.newProject) {
            QPushButton* n = actionButton(actions_.newProject, "start.action.project.new", c);
            n->setProperty("ghost", true);
            row->addWidget(n);
        }
        row->addStretch(1);
        cl->addLayout(row);
        cards->addWidget(c, 1);
    }
    layout->addLayout(cards);
    layout->addSpacing(theme::space::m);

    // ---- recent projects
    auto* recentTitle = new QLabel(tr("RECENT PROJECTS"), content);
    recentTitle->setObjectName("sectionHeader");
    layout->addWidget(recentTitle);
    grid_ = new QGridLayout;
    grid_->setSpacing(theme::space::m);
    layout->addLayout(grid_);
    noRecent_ = new EmptyState("folder-open", tr("Projects you open or create appear here."), content);
    noRecent_->layout()->setContentsMargins(0, theme::space::m, 0, theme::space::m);
    layout->addWidget(noRecent_);
    layout->addStretch(1);

    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(content);
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(scroll);
    setRecentProjects({});
}

QFrame* StartPage::actionCard(const QString& icon, const QString& title, const QString& text) {
    auto* c = new QFrame(this);
    c->setObjectName("actionCard");
    c->setMinimumHeight(200);
    auto* l = new QVBoxLayout(c);
    l->setContentsMargins(theme::space::l, theme::space::l, theme::space::l, theme::space::l);
    l->setSpacing(theme::space::s);
    auto* iconLabel = new QLabel(c);
    const auto paint = [iconLabel, icon] { iconLabel->setPixmap(icons::get(icon).pixmap(24, 24)); };
    paint();
    connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, iconLabel, paint);
    auto* t = new QLabel(title, c);
    t->setObjectName("cardTitle");
    l->addWidget(iconLabel);
    l->addWidget(t);
    l->addWidget(muted(text, c));
    return c;
}

bool StartPage::importCopiesFiles() const { return copy_->isChecked(); }

QString StartPage::relativeDay(const QString& isoUtc) {
    const QDateTime t = QDateTime::fromString(isoUtc, Qt::ISODate);
    if (!t.isValid()) return {};
    const qint64 days = t.toLocalTime().date().daysTo(QDate::currentDate());
    if (days <= 0) return tr("today");
    if (days == 1) return tr("yesterday");
    if (days < 7) return tr("%1 days ago").arg(days);
    return QLocale().toString(t.toLocalTime().date(), QLocale::ShortFormat);
}

void StartPage::setRecentProjects(const QList<RecentEntry>& entries) {
    ++generation_;
    for (Card& c : cards_) {
        grid_->removeWidget(c.frame);
        c.frame->deleteLater();
    }
    cards_.clear();
    int i = 0;
    for (const RecentEntry& e : entries) {
        Card c;
        c.path = e.path;
        c.enabled = e.exists;
        c.opened = relativeDay(e.openedAt);
        c.frame = new QFrame(this);
        c.frame->setObjectName("projectCard");
        c.frame->setCursor(e.exists ? Qt::PointingHandCursor : Qt::ArrowCursor);
        c.frame->setToolTip(QDir::toNativeSeparators(e.path));
        c.frame->setEnabled(true);  // a missing project can still be removed from the list
        c.frame->installEventFilter(this);
        c.frame->setMinimumWidth(220);
        auto* l = new QVBoxLayout(c.frame);
        l->setContentsMargins(theme::space::m, theme::space::m, theme::space::m, theme::space::m);
        c.name = new QLabel(QFileInfo(e.path).completeBaseName(), c.frame);
        c.name->setObjectName("cardTitle");
        c.name->setEnabled(e.exists);
        c.detail = muted(e.exists ? (c.opened.isEmpty() ? QString() : tr("Opened %1").arg(c.opened)) : tr("Not found"), c.frame);
        l->addWidget(c.name);
        l->addWidget(c.detail);
        grid_->addWidget(c.frame, i / 3, i % 3);
        cards_ << c;
        ++i;
    }
    noRecent_->setVisible(cards_.isEmpty());
    // dataset counts: small JSON files, read off the GUI thread
    const std::uint64_t gen = generation_;
    QPointer<StartPage> self(this);
    for (const Card& c : cards_) {
        if (!c.enabled) continue;
        const QString path = c.path;
        QThreadPool::globalInstance()->start([self, gen, path] {
            const project::ProjectSummary s = project::summarizeProject(path.toStdU16String());
            if (!s.exists) return;
            QMetaObject::invokeMethod(
                QCoreApplication::instance(), [self, gen, path, n = s.datasets] {
                    if (self) self->setDatasetCount(gen, path, n);
                },
                Qt::QueuedConnection);
        });
    }
}

void StartPage::setDatasetCount(std::uint64_t generation, const QString& path, int datasets) {
    if (generation != generation_) return;
    for (Card& c : cards_) {
        if (c.path != path) continue;
        QString text = datasets == 1 ? tr("1 dataset") : tr("%1 datasets").arg(datasets);
        if (!c.opened.isEmpty()) text += QStringLiteral(" · ") + tr("opened %1").arg(c.opened);
        c.detail->setText(text);
    }
}

QFrame* StartPage::recentCard(int index) const { return index >= 0 && index < cards_.size() ? cards_[index].frame : nullptr; }
QString StartPage::recentName(int index) const { return index >= 0 && index < cards_.size() ? cards_[index].name->text() : QString(); }
QString StartPage::recentDetail(int index) const { return index >= 0 && index < cards_.size() ? cards_[index].detail->text() : QString(); }
bool StartPage::recentEnabled(int index) const { return index >= 0 && index < cards_.size() && cards_[index].enabled; }

void StartPage::activateRecent(int index) {
    if (recentEnabled(index)) emit recentProjectActivated(cards_[index].path);
}

bool StartPage::eventFilter(QObject* watched, QEvent* event) {
    for (int i = 0; i < cards_.size(); ++i) {
        if (cards_[i].frame != watched) continue;
        if (event->type() == QEvent::MouseButtonRelease && static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton) {
            activateRecent(i);
            return true;
        }
        if (event->type() == QEvent::ContextMenu) {
            QMenu menu(this);
            const QString path = cards_[i].path;
            QAction* open = menu.addAction(tr("Open"), this, [this, i] { activateRecent(i); });
            open->setEnabled(cards_[i].enabled);
            menu.addAction(tr("Remove from list"), this, [this, path] { emit removeRecentRequested(path); });
            menu.exec(static_cast<QContextMenuEvent*>(event)->globalPos());
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

}  // namespace eda::ui
