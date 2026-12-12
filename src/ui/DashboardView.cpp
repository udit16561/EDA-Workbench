#include "ui/DashboardView.h"

#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPdfWriter>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QShortcut>
#include <QTabBar>
#include <QTimer>
#include <QListWidget>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <memory>

#include "assistant/Assistant.h"
#include "assistant/ChartSpec.h"
#include "ui/ChartGallery.h"
#include "ui/EmptyState.h"
#include "ui/FlowLayout.h"
#include "ui/Icons.h"
#include "ui/JobController.h"
#include "ui/Theme.h"
#include "ui/charts/GalleryChart.h"
#include "ui/charts/SelectionModel.h"
#include "ui/charts/SlicerView.h"
#include "ui/theme/Tokens.h"

namespace eda::ui {

namespace charts = data::charts;

namespace {
constexpr int kRowPx = 11 * 8;  // one grid row: 88 px (the 8-pt grid)
QString qs(const std::string& s) { return QString::fromStdString(s); }

QString tileTitle(const DashboardTile& t) {
    if (t.kind == DashboardTile::Kind::Slicer) return QObject::tr("Slicer: %1").arg(qs(t.column));
    return qs(assistant::describeChartSpec(t.spec));
}

// The corner grip of a tile: three short diagonal strokes in the muted text colour.
class Grip : public QWidget {
public:
    explicit Grip(QWidget* parent) : QWidget(parent) {
        setObjectName("dashboardGrip");
        setFixedSize(16, 16);
        setCursor(Qt::SizeFDiagCursor);
        setToolTip(QObject::tr("Drag to resize the tile"));
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(theme::colors(isDarkTheme()).muted, 1.5));
        for (int k = 4; k <= 12; k += 4) p.drawLine(QPointF(width() - 2, height() - 2 - k), QPointF(width() - 2 - k, height() - 2));
    }
};
}  // namespace

// ---- a tile: its title bar (drag to move), the chart, the corner grip (drag to resize)
class DashboardTileFrame : public QFrame {
public:
    DashboardTileFrame(DashboardView* owner, std::size_t at, const QString& title, const QString& note, QWidget* parent)
        : QFrame(parent), index(at), owner_(owner) {
        setObjectName("dashboardTile");
        setProperty("chartCard", true);
        setAttribute(Qt::WA_StyledBackground);
        auto* l = new QVBoxLayout(this);
        l->setContentsMargins(theme::space::xs, theme::space::xs, theme::space::xs, theme::space::xs);
        l->setSpacing(theme::space::xs);
        auto* head = new QHBoxLayout;
        handle_ = new QLabel(title, this);
        handle_->setObjectName("dashboardTileTitle");
        handle_->setCursor(Qt::SizeAllCursor);
        handle_->setToolTip(tr("Drag to move the tile. With the keyboard: arrows move it, Shift+arrows resize it"));
        handle_->setFocusPolicy(Qt::TabFocus);
        handle_->setAccessibleName(tr("Tile: %1").arg(title));
        handle_->setAccessibleDescription(tr("Arrows move the tile, Shift+arrows resize it"));
        handle_->setMinimumWidth(40);
        handle_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);  // elided by the tile's width
        handle_->installEventFilter(this);
        auto* close = new QToolButton(this);
        close->setObjectName("dashboardTileRemove");
        close->setAutoRaise(true);
        close->setAccessibleName(tr("Remove this tile"));
        close->setToolTip(tr("Remove this tile"));
        icons::set(close, "x");
        QObject::connect(close, &QToolButton::clicked, owner, [owner, this] { owner->removeTile(this->index); });
        head->addWidget(handle_, 1);
        head->addWidget(close);
        l->addLayout(head);
        noteLabel = new QLabel(note, this);
        noteLabel->setObjectName("dashboardTileNote");
        noteLabel->setWordWrap(true);
        noteLabel->setVisible(!note.isEmpty());
        l->addWidget(noteLabel);
        body = new QVBoxLayout;
        body->setContentsMargins(0, 0, 0, 0);
        l->addLayout(body, 1);
        grip_ = new Grip(this);
        grip_->installEventFilter(this);
    }
    void setTitle(const QString& t) {
        handle_->setText(t);
        handle_->setAccessibleName(tr("Tile: %1").arg(t));
    }
    QString titleText() const { return handle_->text(); }
    void setNote(const QString& n) {
        noteLabel->setText(n);
        noteLabel->setVisible(!n.isEmpty());
    }

    std::size_t index;
    ChartView* view = nullptr;
    QVBoxLayout* body = nullptr;
    QLabel* noteLabel = nullptr;
    QRect start;  // the geometry when the drag began

protected:
    void resizeEvent(QResizeEvent* e) override {
        QFrame::resizeEvent(e);
        grip_->move(width() - grip_->width() - 1, height() - grip_->height() - 1);
        grip_->raise();
    }
    bool eventFilter(QObject* o, QEvent* e) override {
        const bool move = o == handle_;
        if (!move && o != grip_) return QFrame::eventFilter(o, e);
        switch (e->type()) {
            case QEvent::KeyPress: {  // the keyboard path: arrows move, Shift+arrows resize, one cell a press
                auto* ke = static_cast<QKeyEvent*>(e);
                const int dx = ke->key() == Qt::Key_Left ? -1 : ke->key() == Qt::Key_Right ? 1 : 0;
                const int dy = ke->key() == Qt::Key_Up ? -1 : ke->key() == Qt::Key_Down ? 1 : 0;
                if (!move || (dx == 0 && dy == 0)) return false;
                owner_->nudgeTile(index, dx, dy, ke->modifiers() & Qt::ShiftModifier);
                return true;
            }
            case QEvent::MouseButtonPress: {
                auto* me = static_cast<QMouseEvent*>(e);
                if (me->button() != Qt::LeftButton) return false;
                press_ = me->globalPosition().toPoint();
                start = geometry();
                active_ = true;
                raise();
                return true;
            }
            case QEvent::MouseMove:
            case QEvent::MouseButtonRelease: {
                if (!active_) return false;
                auto* me = static_cast<QMouseEvent*>(e);
                const bool done = e->type() == QEvent::MouseButtonRelease;
                if (done) active_ = false;
                const QPoint d = me->globalPosition().toPoint() - press_;
                if (move) owner_->tileDragged(this, d, done);
                else owner_->tileResized(this, d, done);
                return true;
            }
            default: return false;
        }
    }

private:
    DashboardView* owner_;
    QLabel* handle_ = nullptr;
    QWidget* grip_ = nullptr;
    QPoint press_;
    bool active_ = false;
};

DashboardView::DashboardView(Services services, SelectionModel* selection, QWidget* parent)
    : QWidget(parent), services_(std::move(services)), selection_(selection) {
    setObjectName("dashboardView");
    auto* bar = new FlowLayout(theme::space::s);
    pages_ = new QTabBar(this);
    pages_->setObjectName("dashboard.pages");
    pages_->setDocumentMode(true);
    pages_->setExpanding(false);
    connect(pages_, &QTabBar::currentChanged, this, [this](int i) {
        if (!switching_) setCurrentPage(i);
    });
    bar->addWidget(pages_);
    auto button = [&](const QString& text, const char* name, const QString& tip, std::function<void()> f, bool ghost = true) {
        auto* b = new QPushButton(text, this);
        b->setObjectName(QLatin1String(name));
        b->setToolTip(tip);
        b->setProperty("ghost", ghost);
        connect(b, &QPushButton::clicked, this, std::move(f));
        bar->addWidget(b);
        actions_.push_back(b);
        return b;
    };
    button(tr("+ Page"), "dashboard.addPage", tr("A new, empty page"), [this] { addPage(); });
    button(tr("Rename page…"), "dashboard.renamePage", tr("Give this page another name"), [this] {
        bool ok = false;
        const QString n = QInputDialog::getText(this, tr("Rename page"), tr("Page name:"), QLineEdit::Normal, qs(page() ? page()->name : std::string()), &ok);
        if (ok) renamePage(dash_.current, n);
    });
    button(tr("Delete page"), "dashboard.deletePage", tr("Remove this page and its tiles"), [this] {
        if (page() && !page()->tiles.empty() &&
            QMessageBox::question(this, tr("Delete page"), (page()->tiles.size() == 1 ? tr("Delete \"%1\" and its tile?").arg(qs(page()->name))
                                                       : tr("Delete \"%1\" and its %2 tiles?").arg(qs(page()->name)).arg(page()->tiles.size()))) !=
                QMessageBox::Yes)
            return;
        removePage(dash_.current);
    });
    button(tr("+ Chart"), "dashboard.addChart", tr("Add a chart from the gallery to this page"), [this] {
        if (!dataset_) return;
        ChartGalleryDialog dlg(rolesOf(services_, *dataset_), this);
        if (dlg.exec() != QDialog::Accepted) return;
        if (dlg.spec()) addChartTile(*dlg.spec());
        else QMessageBox::information(this, tr("Dashboard"), tr("This chart opens as a tab in Charts. A dashboard holds the gallery's charts and slicers."));
    }, false);
    button(tr("+ Slicer"), "dashboard.addSlicer", tr("A slicer filters every tile of this page"), [this] { addSlicerTile(); });
    button(tr("Auto dashboard"), "dashboard.auto", tr("Fills a page with 4 to 6 tiles chosen from the column roles"), [this] { autoDashboard(); });
    button(tr("Export page…"), "dashboard.export", tr("Save this page as a PNG picture or a PDF"), [this] {
        const QString p = QFileDialog::getSaveFileName(this, tr("Export page"), QString(), tr("PNG image (*.png);;PDF document (*.pdf)"));
        if (!p.isEmpty() && !exportPage(p)) QMessageBox::warning(this, tr("Export page"), tr("Could not write %1.").arg(p));
    });

    // Final night O2: a removed tile can come back ("Tile removed · Undo", or Ctrl+Z while the bar shows).
    undoBar_ = new QWidget(this);
    undoBar_->setObjectName("dashboardUndoBar");
    undoBar_->setAttribute(Qt::WA_StyledBackground);
    auto* ub = new QHBoxLayout(undoBar_);
    ub->setContentsMargins(theme::space::s, theme::space::xs, theme::space::xs, theme::space::xs);
    undoLabel_ = new QLabel(undoBar_);
    undoLabel_->setObjectName("dashboardUndoLabel");
    auto* undo = new QPushButton(tr("Undo"), undoBar_);
    undo->setObjectName("dashboard.undo");
    undo->setToolTip(tr("Put the tile back (Ctrl+Z)"));
    undo->setProperty("ghost", true);
    connect(undo, &QPushButton::clicked, this, [this] { undoRemoveTile(); });
    ub->addWidget(undoLabel_, 1);
    ub->addWidget(undo);
    undoBar_->hide();
    undoTimer_ = new QTimer(this);
    undoTimer_->setSingleShot(true);
    undoTimer_->setInterval(10000);
    connect(undoTimer_, &QTimer::timeout, this, [this] { hideUndo(); });
    auto* undoKey = new QShortcut(QKeySequence::Undo, this, nullptr, nullptr, Qt::WidgetWithChildrenShortcut);
    connect(undoKey, &QShortcut::activated, this, [this] { undoRemoveTile(); });

    canvas_ = new QWidget;
    canvas_->setObjectName("dashboardCanvas");
    empty_ = new EmptyState("layout-dashboard", tr("This page is empty. Add a chart or a slicer, or let Auto dashboard choose 4 to 6 tiles from the column roles."),
                            canvas_);
    empty_->setAction(tr("Auto dashboard"));
    connect(empty_, &EmptyState::actionTriggered, this, [this] { autoDashboard(); });
    scroll_ = new QScrollArea(this);
    scroll_->setObjectName("dashboardScroll");
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);  // the grid follows the width
    scroll_->setWidget(canvas_);
    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(theme::space::s);
    l->addLayout(bar);
    l->addWidget(undoBar_);
    l->addWidget(scroll_, 1);
    connect(selection_, &SelectionModel::changed, this, [this] {
        if (switching_ || !dataset_ || !page() || isHidden()) return;  // Charts view: the page keeps its filters
        storeFilter();
        emit edited();
    });
    // the tiles' own icons (remove) follow the theme like the charts' (T audit P3, final night O2)
    connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, this, [this] { icons::applyIcons(this); });
    setDataset(std::nullopt);
}

DashboardPage* DashboardView::page() {
    if (dash_.pages.empty()) return nullptr;
    return &dash_.pages[static_cast<std::size_t>(std::clamp(dash_.current, 0, static_cast<int>(dash_.pages.size()) - 1))];
}

void DashboardView::setDataset(const std::optional<data::DatasetInfo>& dataset) {
    if (dataset && dataset_ && dataset->id == dataset_->id && dataset->relation == dataset_->relation) return;
    if (dataset_) others_[dash_.dataset] = toJson(dash_);
    hideUndo();
    fitPending_.clear();
    dataset_ = dataset;
    dash_ = {};
    if (dataset_) {
        dash_.dataset = dataset_->name;
        if (auto it = others_.find(dataset_->name); it != others_.end()) {
            if (auto d = dashboardFromJson(it->second, *dataset_, &skipped_)) dash_ = std::move(*d);
            dash_.dataset = dataset_->name;
            others_.erase(it);
        }
        if (dash_.pages.empty()) dash_.pages.push_back({tr("Page 1").toStdString(), {}, {}});
    }
    for (QPushButton* b : actions_) b->setEnabled(dataset_.has_value());
    refreshPages();
    switching_ = true;
    if (dataset_ && page() && !page()->filter.empty() && !isHidden()) selection_->setFilter(dataset_->id, page()->filter);
    switching_ = false;
    rebuild();
}

QJsonObject DashboardView::json() const {
    QJsonObject all;
    for (const auto& [name, o] : others_) all.insert(qs(name), o);
    const bool used = dash_.pages.size() > 1 || (!dash_.pages.empty() && (!dash_.pages[0].tiles.empty() || !dash_.pages[0].filter.empty()));
    if (dataset_ && used) all.insert(qs(dash_.dataset), toJson(dash_));
    return all;
}

void DashboardView::load(const QJsonObject& all) {
    others_.clear();
    skipped_ = 0;
    for (auto it = all.begin(); it != all.end(); ++it)
        if (it.value().isObject() && it.key().size() <= 1000) others_[it.key().toStdString()] = it.value().toObject();
        else ++skipped_;
    const auto ds = dataset_;
    const int before = skipped_;
    dataset_.reset();  // read the current dataset's dashboard again
    dash_ = {};
    setDataset(ds);
    skipped_ += before;
}

void DashboardView::activate() {
    if (!dataset_ || !page()) return;
    switching_ = true;
    selection_->setFilter(dataset_->id, page()->filter);
    switching_ = false;
}

void DashboardView::refreshPages() {
    switching_ = true;
    while (pages_->count() > 0) pages_->removeTab(0);
    for (const auto& p : dash_.pages) pages_->addTab(qs(p.name));
    pages_->setCurrentIndex(dash_.current);
    pages_->setVisible(dataset_.has_value());
    switching_ = false;
}

void DashboardView::storeFilter() {
    if (dataset_ && page() && selection_->datasetId() == dataset_->id) page()->filter = selection_->filter();
}

void DashboardView::setCurrentPage(int index) {
    if (index < 0 || index >= static_cast<int>(dash_.pages.size())) return;
    storeFilter();
    dash_.current = index;
    fitPending_.clear();
    switching_ = true;
    if (dataset_) selection_->setFilter(dataset_->id, page()->filter);  // each page has its own filters
    pages_->setCurrentIndex(index);
    switching_ = false;
    rebuild();
    emit edited();
}

int DashboardView::addPage(const QString& name) {
    if (!dataset_ || static_cast<int>(dash_.pages.size()) >= kDashMaxPages) return -1;
    storeFilter();
    dash_.pages.push_back({(name.isEmpty() ? tr("Page %1").arg(dash_.pages.size() + 1) : name.left(100)).toStdString(), {}, {}});
    refreshPages();
    setCurrentPage(static_cast<int>(dash_.pages.size()) - 1);
    return dash_.current;
}

void DashboardView::renamePage(int index, const QString& name) {
    const QString n = name.trimmed().left(100);
    if (index < 0 || index >= static_cast<int>(dash_.pages.size()) || n.isEmpty()) return;
    dash_.pages[static_cast<std::size_t>(index)].name = n.toStdString();
    refreshPages();
    emit edited();
}

void DashboardView::removePage(int index) {
    if (index < 0 || index >= static_cast<int>(dash_.pages.size())) return;
    hideUndo();  // the page numbers change
    dash_.pages.erase(dash_.pages.begin() + index);
    if (dash_.pages.empty()) dash_.pages.push_back({tr("Page 1").toStdString(), {}, {}});
    dash_.current = std::min(dash_.current, static_cast<int>(dash_.pages.size()) - 1);
    refreshPages();
    switching_ = true;
    if (dataset_) selection_->setFilter(dataset_->id, page()->filter);
    switching_ = false;
    rebuild();
    emit edited();
}

ChartView* DashboardView::addChartTile(const charts::GallerySpec& spec, const std::string& note) {
    if (!dataset_ || !page() || static_cast<int>(page()->tiles.size()) >= kDashMaxTiles) return nullptr;
    DashboardTile t;
    t.spec = spec;
    t.note = note;
    if (t.isKpi()) t.w = 4, t.h = spec.x.empty() ? 3 : 4;  // room for the trend line
    else if (spec.kind == charts::GalleryKind::Line || spec.kind == charts::GalleryKind::Area || spec.kind == charts::GalleryKind::Combo) t.w = 8, t.h = 4;
    else t.w = 6, t.h = 4;
    placeTile(*page(), t);
    page()->tiles.push_back(std::move(t));
    rebuild();
    emit edited();
    return frames_.empty() ? nullptr : frames_.back()->view;
}

ChartView* DashboardView::addSlicerTile(const std::string& column) {
    if (!dataset_ || !page() || static_cast<int>(page()->tiles.size()) >= kDashMaxTiles) return nullptr;
    DashboardTile t;
    t.kind = DashboardTile::Kind::Slicer;
    t.column = column;
    if (t.column.empty()) {  // the first category, else the first column
        const auto roles = rolesOf(services_, *dataset_);
        t.column = !roles.categories.empty() ? roles.categories.front() : dataset_->columns.empty() ? std::string() : dataset_->columns.front().name;
    }
    if (t.column.empty()) return nullptr;
    t.w = 4;
    t.h = 4;
    placeTile(*page(), t);
    page()->tiles.push_back(std::move(t));
    fitPending_.push_back(page()->tiles.size() - 1);
    rebuild();
    emit edited();
    return frames_.empty() ? nullptr : frames_.back()->view;
}

void DashboardView::removeTile(std::size_t index) {
    if (!page() || index >= page()->tiles.size()) return;
    const QString title = index < frames_.size() ? frames_[index]->titleText() : tileTitle(page()->tiles[index]);
    removed_ = Removed{dash_.current, index, page()->tiles[index]};
    page()->tiles.erase(page()->tiles.begin() + static_cast<std::ptrdiff_t>(index));
    undoLabel_->setText(tr("Tile removed · %1").arg(title));
    undoBar_->show();
    undoTimer_->start();
    rebuild();
    emit edited();
}

bool DashboardView::undoRemoveTile() {
    if (!removed_ || removed_->page >= static_cast<int>(dash_.pages.size()) || !page()) {
        hideUndo();
        return false;
    }
    const Removed r = *removed_;
    if (r.page != dash_.current) setCurrentPage(r.page);
    auto& tiles = page()->tiles;
    const std::size_t at = std::min(r.index, tiles.size());
    tiles.insert(tiles.begin() + static_cast<std::ptrdiff_t>(at), r.tile);
    resolveOverlaps(*page(), at);  // back in its place; a tile added there meanwhile moves down
    hideUndo();
    rebuild();
    emit edited();
    return true;
}

void DashboardView::hideUndo() {
    removed_.reset();
    undoTimer_->stop();
    undoBar_->hide();
}

void DashboardView::moveTile(std::size_t index, int x, int y) {
    if (!page() || index >= page()->tiles.size()) return;
    DashboardTile& t = page()->tiles[index];
    t.x = std::clamp(x, 0, kDashColumns - t.w);
    t.y = std::clamp(y, 0, kDashMaxRows - t.h);
    resolveOverlaps(*page(), index);
    layoutTiles();
    emit edited();
}

void DashboardView::resizeTile(std::size_t index, int w, int h) {
    if (!page() || index >= page()->tiles.size()) return;
    DashboardTile& t = page()->tiles[index];
    t.w = std::clamp(w, 1, kDashColumns - t.x);
    t.h = std::clamp(h, 1, 12);
    resolveOverlaps(*page(), index);
    layoutTiles();
    emit edited();
}

void DashboardView::nudgeTile(std::size_t index, int dx, int dy, bool resize) {
    if (!page() || index >= page()->tiles.size()) return;
    const DashboardTile t = page()->tiles[index];
    if (resize) resizeTile(index, t.w + dx, t.h + dy);
    else moveTile(index, t.x + dx, t.y + dy);
}

std::vector<ChartView*> DashboardView::tileViews() const {
    std::vector<ChartView*> out;
    for (const auto* f : frames_) out.push_back(f->view);
    return out;
}

double DashboardView::cellWidth() const { return std::max(24.0, (canvas_->width() - theme::space::s) / double(kDashColumns)); }

QRect DashboardView::tileRect(std::size_t i) const {
    if (dash_.pages.empty()) return {};
    const auto& p = dash_.pages[static_cast<std::size_t>(dash_.current)];
    if (i >= p.tiles.size()) return {};
    const DashboardTile& t = p.tiles[i];
    const double cw = cellWidth();
    const int gap = theme::space::s;
    return QRect(static_cast<int>(std::lround(gap + t.x * cw)), gap + t.y * kRowPx, static_cast<int>(std::lround(t.w * cw - gap)), t.h * kRowPx - gap);
}

void DashboardView::layoutTiles() {
    int bottom = 0;
    for (std::size_t i = 0; i < frames_.size(); ++i) {
        frames_[i]->setGeometry(tileRect(i));
        bottom = std::max(bottom, tileRect(i).bottom());
    }
    canvas_->setMinimumHeight(bottom + 2 * kRowPx);  // room to drop a tile below the others
    if (empty_->isVisible()) empty_->setGeometry(canvas_->rect().adjusted(theme::space::l, theme::space::l, -theme::space::l, -theme::space::l));
}

void DashboardView::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    layoutTiles();
}

void DashboardView::rebuild() {
    for (auto* f : frames_) {
        f->hide();
        f->deleteLater();
    }
    frames_.clear();
    DashboardPage* p = page();
    empty_->setVisible(dataset_ && p && p->tiles.empty());
    if (!dataset_) empty_->setVisible(false);
    if (!dataset_ || !p) {
        layoutTiles();
        return;
    }
    for (std::size_t i = 0; i < p->tiles.size(); ++i) {
        const DashboardTile& t = p->tiles[i];
        auto* f = new DashboardTileFrame(this, i, tileTitle(t), qs(t.note), canvas_);
        if (t.kind == DashboardTile::Kind::Slicer) {
            auto* s = new SlicerView(services_, selection_, *dataset_, t.column, f);
            s->setCompact(true, false);  // its column and Reset stay
            connect(s, &SlicerView::columnChanged, this, [this, f, s] {
                if (page() && f->index < page()->tiles.size()) page()->tiles[f->index].column = s->column();
                emit edited();
            });
            if (std::find(fitPending_.begin(), fitPending_.end(), i) != fitPending_.end())
                connect(s, &ChartView::rendered, f, [this, f] { fitSlicer(f); }, Qt::QueuedConnection);
            f->view = s;
        } else {
            auto* g = new GalleryChart(services_, selection_, *dataset_, t.spec, f);
            g->setCompact(true);
            connect(g, &ChartView::styleRequested, this, [this, g] { emit chartStyleRequested(g); });
            // a title set in Format names the tile too (else the chart's own description)
            connect(g, &ChartView::rendered, f, [f, g, t0 = tileTitle(t)] {
                const QString own = g->format().title.trimmed();
                f->setTitle(own.isEmpty() ? t0 : own);
            });
            f->view = g;
        }
        f->body->addWidget(f->view, 1);
        f->show();
        frames_.push_back(f);
    }
    layoutTiles();
}

void DashboardView::tileDragged(DashboardTileFrame* f, QPoint d, bool done) {
    if (!done) {
        f->move(f->start.topLeft() + d);
        return;
    }
    const double cw = cellWidth();
    const QPoint at = f->start.topLeft() + d;
    moveTile(f->index, static_cast<int>(std::lround((at.x() - theme::space::s) / cw)), static_cast<int>(std::lround((at.y() - theme::space::s) / double(kRowPx))));
}

void DashboardView::tileResized(DashboardTileFrame* f, QPoint d, bool done) {
    const QSize sz(std::max(80, f->start.width() + d.x()), std::max(kRowPx - theme::space::s, f->start.height() + d.y()));
    if (!done) {
        f->resize(sz);
        return;
    }
    const double cw = cellWidth();
    resizeTile(f->index, static_cast<int>(std::lround((sz.width() + theme::space::s) / cw)), static_cast<int>(std::lround((sz.height() + theme::space::s) / double(kRowPx))));
}

// A new category slicer with few values: the tile is as tall as its list needs (at least 2 rows, at most 4).
void DashboardView::fitSlicer(DashboardTileFrame* f) {
    if (std::find(frames_.begin(), frames_.end(), f) == frames_.end()) return;  // rebuilt meanwhile
    auto it = std::find(fitPending_.begin(), fitPending_.end(), f->index);
    if (it == fitPending_.end() || !page() || f->index >= page()->tiles.size()) return;
    auto* s = qobject_cast<SlicerView*>(f->view);
    if (!s || s->list()->isHidden() || s->list()->count() == 0) return;  // a range slicer keeps its size
    fitPending_.erase(it);
    QListWidget* list = s->list();
    const int needed = f->height() - list->viewport()->height() + list->sizeHintForRow(0) * list->count() + 2 * list->frameWidth();
    const int h = std::clamp((needed + theme::space::s + kRowPx - 1) / kRowPx, 2, 4);
    if (h < page()->tiles[f->index].h) resizeTile(f->index, page()->tiles[f->index].w, h);
}

// ---- Auto dashboard: the fixed chart rules from the column roles; with the Assistant, one line per tile
int DashboardView::autoDashboard() {
    if (!dataset_) return 0;
    if (page() && !page()->tiles.empty()) addPage(tr("Overview"));
    else if (page()) renamePage(dash_.current, tr("Overview"));
    const auto roles = rolesOf(services_, *dataset_);
    const std::string v = roles.values.empty() ? std::string() : roles.values.front();
    const std::string cat = roles.categories.empty() ? std::string() : roles.categories.front();
    const std::string cat2 = roles.categories.size() > 1 ? roles.categories[1] : cat;
    struct Plan {
        charts::GallerySpec spec;
        QString why;
        bool slicer = false;
    };
    std::vector<Plan> plan;
    auto spec = [](charts::GalleryKind k, const std::string& x, const std::string& m, const std::string& agg) {
        charts::GallerySpec s;
        s.kind = k;
        s.x = x;
        if (!m.empty()) s.measures = {m};
        s.agg = m.empty() ? "sum" : agg;  // no measure: the number of rows
        if (k == charts::GalleryKind::Pie || k == charts::GalleryKind::Donut) s.topN = 8;
        return s;
    };
    plan.push_back({spec(charts::GalleryKind::Kpi, {}, {}, "sum"), tr("Rows: how much data every other tile summarises.")});
    if (!v.empty()) plan.push_back({spec(charts::GalleryKind::Kpi, {}, v, "avg"), tr("Average %1: the first measure of the table.").arg(qs(v))});
    if (!roles.time.empty())
        plan.push_back({spec(charts::GalleryKind::Line, roles.time, v, "avg"),
                        v.empty() ? tr("Rows over %1: trends, seasons and gaps show here first.").arg(qs(roles.time))
                                  : tr("%1 over %2: trends, seasons and gaps show here first.").arg(qs(v), qs(roles.time))});
    if (!cat.empty())
        plan.push_back({spec(charts::GalleryKind::Column, cat, v, "avg"),
                        v.empty() ? tr("Rows per %1, largest first.").arg(qs(cat)) : tr("Average %1 per %2, largest first.").arg(qs(v), qs(cat))});
    if (!cat2.empty()) plan.push_back({spec(charts::GalleryKind::Donut, cat2, {}, "sum"), tr("Share of rows per %1: which values dominate.").arg(qs(cat2))});
    if (!v.empty() && plan.size() < 4) plan.push_back({spec(charts::GalleryKind::Column, v, {}, "sum"), tr("How %1 is spread: rows per range of values.").arg(qs(v))});
    if (!cat.empty() || !roles.time.empty()) {
        Plan s;
        s.slicer = true;
        s.spec.x = !cat.empty() ? cat : roles.time;
        s.why = tr("Slicer: filters every tile of this page by %1.").arg(qs(s.spec.x));
        plan.push_back(s);
    }
    int added = 0;
    for (const Plan& p : plan) {
        if (added >= 6) break;
        if (p.slicer) {
            if (addSlicerTile(p.spec.x)) {
                page()->tiles.back().note = p.why.toStdString();
                ++added;
            }
            continue;
        }
        if (!assistant::validateChartSpec(p.spec, *dataset_).empty()) continue;  // the same checks as every saved chart
        if (addChartTile(p.spec, p.why.toStdString())) ++added;
    }
    // the KPI cards share the whole top band (2 cards: half each), no empty columns at its end
    std::vector<std::size_t> kpis;
    for (std::size_t i = 0; i < page()->tiles.size(); ++i)
        if (page()->tiles[i].isKpi() && page()->tiles[i].y == 0) kpis.push_back(i);
    if (!kpis.empty() && kpis.size() < 3) {
        const int w = kDashColumns / static_cast<int>(kpis.size());
        for (std::size_t k = 0; k < kpis.size(); ++k) {
            page()->tiles[kpis[k]].x = static_cast<int>(k) * w;
            page()->tiles[kpis[k]].w = w;
        }
        for (std::size_t k : kpis) resolveOverlaps(*page(), k);
    }
    rebuild();
    if (services_.assistant) {
        std::vector<std::size_t> charts;
        for (std::size_t i = 0; i < frames_.size(); ++i)
            if (qobject_cast<GalleryChart*>(frames_[i]->view)) charts.push_back(i);
        askAssistant(std::move(charts));
    }
    emit edited();
    return added;
}

// The Assistant reads what the tile draws (its CSV, never rows; every number checked, A3) and adds one line.
void DashboardView::askAssistant(std::vector<std::size_t> indices) {
    if (indices.empty() || indices.front() >= frames_.size()) return;
    const std::size_t index = indices.front();
    indices.erase(indices.begin());
    ChartView* v = frames_[index]->view;
    QPointer<ChartView> view(v);
    QPointer<DashboardView> guard(this);
    const int pageIndex = dash_.current;
    auto next = [guard, indices, pageIndex] {  // the next tile, while its page is still shown
        if (guard && guard->dash_.current == pageIndex) guard->askAssistant(indices);
    };
    auto run = [this, view, index, pageIndex, next] {
        if (!view) return next();
        const QJsonObject facts = assistant::chartFacts(view->title().toStdString(), view->badgeText().toStdString(), view->csvText().toStdString());
        auto backend = services_.assistant;
        auto out = std::make_shared<std::optional<assistant::Explanation>>();
        QPointer<DashboardView> self(this);
        services_.jobs->submit(
            tr("Dashboard tile: %1").arg(view->title()), JobLane::Background,
            [backend, facts, out](JobContext& ctx) -> Status {
                auto r = assistant::explainChart(*backend, facts, &ctx.token());
                if (!r) return r.status();
                *out = std::move(*r);
                return Status::ok();
            },
            [self, out, index, pageIndex, next](const JobSnapshot& snap) {
                next();
                if (!self || snap.state != JobState::Completed || !*out || !(*out)->shown) return;  // nothing unchecked is shown
                if (pageIndex >= static_cast<int>(self->dash_.pages.size())) return;
                auto& tiles = self->dash_.pages[static_cast<std::size_t>(pageIndex)].tiles;
                if (index >= tiles.size()) return;
                QString line = QString::fromStdString((*out)->text);
                line.remove(QRegularExpression(QStringLiteral("\\s*\\[[^\\]]*\\]")));  // the citations stay in Explain
                const int stop = line.indexOf(QLatin1String(". "));
                if (stop > 0) line = line.left(stop + 1);
                std::string& note = tiles[index].note;
                if (note.find("\nAssistant: ") != std::string::npos) note.erase(note.find("\nAssistant: "));
                note += "\n" + tr("Assistant: %1").arg(line.trimmed()).toStdString();
                if (pageIndex == self->dash_.current && index < self->frames_.size()) self->frames_[index]->setNote(qs(note));
                emit self->edited();
            });
    };
    if (v->renders() > 0 && !v->isBusy()) run();
    else {
        auto conn = std::make_shared<QMetaObject::Connection>();
        *conn = connect(v, &ChartView::rendered, this, [run, conn] {
            QObject::disconnect(*conn);
            run();
        });
    }
}

QImage DashboardView::pageImage() {
    int bottom = 0;
    for (std::size_t i = 0; i < frames_.size(); ++i) {
        frames_[i]->view->settle();
        bottom = std::max(bottom, tileRect(i).bottom() + theme::space::s);
    }
    if (frames_.empty()) return {};
    const QPixmap pm = canvas_->grab(QRect(0, 0, canvas_->width(), bottom + 1));
    return pm.toImage();
}

bool DashboardView::exportPage(const QString& path) {
    const QImage img = pageImage();
    if (img.isNull()) return false;
    if (path.endsWith(QLatin1String(".pdf"), Qt::CaseInsensitive)) {
        QPdfWriter pdf(path);
        pdf.setPageSize(QPageSize(QPageSize::A4));
        pdf.setPageOrientation(img.width() >= img.height() ? QPageLayout::Landscape : QPageLayout::Portrait);
        pdf.setTitle(page() ? qs(page()->name) : QString());
        QPainter p;
        if (!p.begin(&pdf)) return false;
        const QRect r = p.viewport();
        const QSize s = img.size().scaled(r.size(), Qt::KeepAspectRatio);
        p.drawImage(QRect(r.topLeft(), s), img);
        return p.end();
    }
    return img.save(path, "PNG");
}

}  // namespace eda::ui
