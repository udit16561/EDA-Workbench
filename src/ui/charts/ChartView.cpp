#include "ui/charts/ChartView.h"
#include "core/SafeText.h"
#include "ui/charts/ChartStyles.h"

#include <QApplication>
#include <QBuffer>
#include <QFile>
#include <QImage>
#include <QContextMenuEvent>
#include <QFileDialog>
#include <QFrame>
#include <QDockWidget>
#include <QMainWindow>
#include <QSignalBlocker>
#include <QPushButton>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QPainter>
#include <QPointer>
#include <QSvgGenerator>
#include <QTextStream>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <qwt_plot.h>
#include <qwt_plot_grid.h>
#include <qwt_plot_marker.h>
#include <qwt_plot_renderer.h>
#include <qwt_scale_div.h>
#include <qwt_scale_engine.h>
#include <qwt_text.h>

#include <tuple>

#include "assistant/Assistant.h"
#include "ui/Icons.h"
#include "ui/JobController.h"
#include "ui/SaveFile.h"
#include "ui/Theme.h"
#include "ui/charts/ChartStyle.h"
#include "ui/theme/Tokens.h"

namespace eda::ui {

ChartView::ChartView(Services services, SelectionModel* selection, const data::DatasetInfo& dataset, const QString& title,
                     QWidget* parent)
    : QWidget(parent), services_(std::move(services)), selection_(selection), dataset_(dataset) {
    setObjectName("chartView");
    title_ = new QLabel(title, this);
    title_->setObjectName("sectionHeader");
    ownTitle_ = title;
    badge_ = new QLabel(this);
    badge_->setObjectName("samplingBadge");
    badge_->setWordWrap(true);  // v1.4 S1: a narrow card wraps the badge, never the window (1366 px at 16 pt)
    badge_->setToolTip(tr("What this chart shows: every row, an aggregate (envelope or bins) or a sample. Charts never draw "
                          "millions of raw points; DuckDB prepares the marks."));
    auto* exportBtn = new QToolButton(this);
    exportBtn->setObjectName("chartExport");
    exportBtn->setText(tr("Export"));
    exportBtn->setPopupMode(QToolButton::InstantPopup);
    icons::set(exportBtn, QStringLiteral("file-output"));
    exportBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    auto* menu = new QMenu(exportBtn);
    menu->addAction(tr("Image (PNG or SVG)…"), this, [this] {
        const QString p = QFileDialog::getSaveFileName(this, tr("Export chart"), QString(), tr("PNG image (*.png);;SVG drawing (*.svg)"));
        if (!p.isEmpty()) exportImage(p);
    });
    menu->addAction(tr("Data behind the chart (CSV)…"), this, [this] {
        const QString p = QFileDialog::getSaveFileName(this, tr("Export chart data"), QString(), tr("CSV (*.csv)"));
        if (!p.isEmpty()) exportData(p);
    });
    exportBtn->setMenu(menu);
    auto* styleBtn = new QToolButton(this);
    customize_ = styleBtn;
    styleBtn->setObjectName("chartStyle");
    styleBtn->setText(tr("Customize"));  // v1.4 S1: one name on every chart (format and style)
    styleBtn->setToolTip(tr("Customize this chart: title, axes, gridlines, reference lines, colours, background, fonts and legend"));
    icons::set(styleBtn, QStringLiteral("sliders-horizontal"));
    styleBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    connect(styleBtn, &QToolButton::clicked, this, &ChartView::styleRequested);
    // v1.1 A4: Explain this chart
    explainBtn_ = new QToolButton(this);
    explainBtn_->setObjectName("chartExplain");
    explainBtn_->setText(tr("Explain"));
    explainBtn_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    if (services_.assistant) {
        icons::set(explainBtn_, QStringLiteral("brain"));
        explainBtn_->setToolTip(tr("The Assistant explains what this chart shows, from the values it draws (never the rows). "
                                   "Every number is checked."));
    } else {
        icons::set(explainBtn_, QStringLiteral("lock"));
        explainBtn_->setEnabled(false);
        explainBtn_->setToolTip(tr("Locked: %1 Help > Install Assistant… adds it.")
                                    .arg(QString::fromStdString(services_.assistantLockedReason.empty() ? std::string("the Assistant is not installed.")
                                                                                                        : services_.assistantLockedReason)));
    }
    connect(explainBtn_, &QToolButton::clicked, this, [this] { explain(false); });

    maxBtn_ = new QToolButton(this);
    maxBtn_->setObjectName("chartMaximise");
    maxBtn_->setCheckable(true);
    maxBtn_->setAccessibleName(tr("Maximise chart"));
    maxBtn_->setToolTip(tr("Maximise: hide the side panels so the chart fills the window (again to restore)"));
    icons::set(maxBtn_, QStringLiteral("maximize-2"));
    connect(maxBtn_, &QToolButton::toggled, this, &ChartView::setMaximised);

    auto* header = new QHBoxLayout;
    header->setSpacing(theme::space::s);
    header->addWidget(title_);
    header->addWidget(badge_, 1);
    header->addWidget(explainBtn_);
    header->addWidget(styleBtn);
    header->addWidget(exportBtn);
    header->addWidget(maxBtn_);
    setProperty("chartCard", true);  // the card border and its hover state (QSS, Tokens.cpp)
    setAttribute(Qt::WA_StyledBackground);
    setAttribute(Qt::WA_Hover);
    controls_ = new FlowLayout(theme::space::s);
    layout_ = new QVBoxLayout(this);
    layout_->setContentsMargins(theme::space::s, theme::space::s, theme::space::s, theme::space::s);
    layout_->setSpacing(theme::space::s);
    layout_->addLayout(header);
    subtitle_ = new QLabel(this);  // v1.4 S1: the format's subtitle
    subtitle_->setObjectName("chartSubtitle");
    subtitle_->setProperty("muted", true);
    subtitle_->setWordWrap(true);
    subtitle_->hide();
    layout_->addWidget(subtitle_);
    layout_->addLayout(controls_);
    explainCard_ = new QFrame(this);
    explainCard_->setObjectName("recommendationCard");
    auto* el = new QVBoxLayout(explainCard_);
    el->setContentsMargins(theme::space::m, theme::space::s, theme::space::m, theme::space::s);
    el->setSpacing(theme::space::xs);
    explainText_ = new QLabel(explainCard_);
    explainText_->setObjectName("chartExplanation");
    explainText_->setWordWrap(true);
    explainText_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    explainCited_ = new QLabel(explainCard_);
    explainCited_->setObjectName("assistantCited");
    explainCited_->setWordWrap(true);
    auto* eb = new QHBoxLayout;
    nextBtn_ = new QPushButton(tr("What should I check next?"), explainCard_);
    nextBtn_->setObjectName("chartNextChecks");
    nextBtn_->setProperty("ghost", true);
    connect(nextBtn_, &QPushButton::clicked, this, [this] { explain(true); });
    auto* closeBtn = new QPushButton(tr("Close"), explainCard_);
    closeBtn->setObjectName("chartExplainClose");
    closeBtn->setProperty("ghost", true);
    connect(closeBtn, &QPushButton::clicked, explainCard_, &QWidget::hide);
    eb->addWidget(nextBtn_);
    eb->addStretch(1);
    eb->addWidget(closeBtn);
    el->addWidget(explainText_);
    el->addWidget(explainCited_);
    el->addLayout(eb);
    explainCard_->hide();
    layout_->addWidget(explainCard_);
    frame_ = new QWidget(this);
    frame_->setObjectName("chartFrame");
    frameLayout_ = new QGridLayout(frame_);
    frameLayout_->setContentsMargins(0, 0, 0, 0);
    frameLayout_->setSpacing(theme::space::xs);
    frameLayout_->setRowStretch(1, 1);
    frameLayout_->setColumnStretch(0, 1);
    legend_ = new QLabel(frame_);
    legend_->setObjectName("chartLegend");
    legend_->setTextFormat(Qt::RichText);
    legend_->hide();
    layout_->addWidget(frame_, 1);
    look_ = plotstyle::Styles::instance().currentLook();
    connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, this, &ChartView::updateStyle);
    // T audit P3 (final night O2): the header icons follow the theme also outside the main window (a dialog,
    // a floating chart); before, they kept the colour they were made with and looked dim in the dark theme
    connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, this, [this] { icons::applyIcons(this); });
    connect(&plotstyle::Styles::instance(), &plotstyle::Styles::changed, this, &ChartView::updateStyle);
    // the key names the derived class, which is only known once its constructor has run
    QTimer::singleShot(0, this, &ChartView::updateStyle);
}

void ChartView::restyle() {
    for (QwtPlot* p : findChildren<QwtPlot*>()) chartstyle::apply(p, look_);
    if (content_) content_->update();
}

QString ChartView::styleKey() const { return QLatin1String(metaObject()->className()) + QLatin1Char('|') + QString::fromStdString(dataset_.name); }

plotstyle::PlotStyle ChartView::plotStyle() const { return plotstyle::Styles::instance().effective(styleKey()); }

bool ChartView::hasOwnStyle() const { return plotstyle::Styles::instance().chart(styleKey()).has_value(); }

void ChartView::setPlotStyle(const std::optional<plotstyle::PlotStyle>& style) { plotstyle::Styles::instance().setChart(styleKey(), style); }

QStringList ChartView::seriesNames() const { return {tr("Marks")}; }

void ChartView::updateStyle() {
    const plotstyle::PlotStyle st = plotStyle();
    look_ = plotstyle::resolve(st, isDarkTheme());
    // the title keeps the look of a section header unless the style names a font or a size
    if (st.titlePt > 0 || !st.fontFamily.isEmpty()) {
        const QFont& f = look_.titleFont;
        title_->setStyleSheet(QStringLiteral("font-family: \"%1\"; %2; font-weight: 600;")
                                  .arg(f.family(), f.pointSize() > 0 ? QStringLiteral("font-size: %1pt").arg(f.pointSize())
                                                                     : QStringLiteral("font-size: %1px").arg(f.pixelSize())));
    } else {
        title_->setStyleSheet(QString());
    }
    placeLegend();
    restyle();
    if (!formatLoaded_ && formatScope() != FormatScope::Gallery) {  // the key names the derived class: known only now
        formatLoaded_ = true;
        if (const auto saved = ChartFormats::instance().get(QStringLiteral("view|") + styleKey()))
            viewFormat_ = chartFormatFromJson((*saved)["format"].toObject());
        else if (const auto style = ChartStyles::instance().defaultFor(formatKind()))  // v1.4 S1: My styles
            viewFormat_ = ChartStyles::lookOnly(*style);
        connect(this, &ChartView::rendered, this, &ChartView::applyViewFormat);
    }
    applyViewFormat();
}

ChartView::FormatScope ChartView::formatScope() const { return formatPlots().empty() ? FormatScope::Basic : FormatScope::Plot; }

std::vector<QwtPlot*> ChartView::formatPlots() const {
    if (QwtPlot* p = exportPlot()) return {p};
    return {};
}

void ChartView::setFormat(const ChartFormat& f) {
    if (f == viewFormat_) return;
    viewFormat_ = f;
    ChartFormats::instance().set(QStringLiteral("view|") + styleKey(), f.isDefault() ? QJsonObject() : QJsonObject{{"format", toJson(f)}});
    applyViewFormat();
}

// The format on the header (title, subtitle) and on Qwt plots (axis titles, y range, log scale, gridlines,
// constant and target lines). What the format leaves at its default stays as the chart draws it.
void ChartView::applyViewFormat() {
    if (formatScope() == FormatScope::Gallery) return;
    const ChartFormat& f = viewFormat_;
    title_->setText(f.title.isEmpty() ? ownTitle_ : f.title);
    if (!f.titleFamily.isEmpty() || f.titlePt > 0) {
        QFont font = title_->font();
        if (!f.titleFamily.isEmpty()) font.setFamily(f.titleFamily);
        if (f.titlePt > 0) font.setPointSize(f.titlePt);
        title_->setFont(font);
    }
    title_->setAlignment(f.titleAlign == ChartFormat::Align::Center  ? Qt::AlignHCenter | Qt::AlignVCenter
                         : f.titleAlign == ChartFormat::Align::Right ? Qt::AlignRight | Qt::AlignVCenter
                                                                     : Qt::AlignLeft | Qt::AlignVCenter);
    subtitle_->setText(f.subtitle);
    subtitle_->setVisible(!f.subtitle.isEmpty());
    const ChartFormat d;
    for (QwtPlot* p : formatPlots()) {
        // axis titles: the chart's own come back when the format's are emptied
        for (const auto& [axis, text, key] : {std::tuple{int(QwtPlot::xBottom), f.xTitle, "edaOwnX"}, std::tuple{int(QwtPlot::yLeft), f.yTitle, "edaOwnY"}}) {
            if (!p->property(key).isValid()) p->setProperty(key, p->axisTitle(axis).text());
            p->setAxisTitle(axis, text.isEmpty() ? p->property(key).toString() : text);
        }
        // y range and log scale
        const bool wasLog = p->property("edaLog").toBool();
        if (f.yLog != wasLog) {
            if (f.yLog) p->setAxisScaleEngine(QwtPlot::yLeft, new QwtLogScaleEngine);
            else p->setAxisScaleEngine(QwtPlot::yLeft, new QwtLinearScaleEngine);
            p->setProperty("edaLog", f.yLog);
        }
        if (f.yMin || f.yMax) {
            const QwtScaleDiv cur = p->axisScaleDiv(QwtPlot::yLeft);
            const double lo = f.yMin.value_or(cur.lowerBound()), hi = f.yMax.value_or(cur.upperBound());
            if (hi > lo && (!f.yLog || lo > 0)) p->setAxisScale(QwtPlot::yLeft, lo, hi);
            p->setProperty("edaFixedY", true);
        } else if (p->property("edaFixedY").toBool()) {
            p->setAxisAutoScale(QwtPlot::yLeft, true);
            p->setProperty("edaFixedY", false);
        }
        // gridlines: only once the format changes them (else the plot style's grid stays)
        const bool gridEdited = f.gridXMajor != d.gridXMajor || f.gridYMajor != d.gridYMajor || f.gridXMinor || f.gridYMinor || f.gridColor.isValid() ||
                                f.gridWidth != d.gridWidth || f.gridDash != d.gridDash || f.gridOpacity != d.gridOpacity;
        if (gridEdited)
            for (QwtPlotItem* it : p->itemList(QwtPlotItem::Rtti_PlotGrid)) {
                auto* g = static_cast<QwtPlotGrid*>(it);
                g->enableY(f.gridYMajor), g->enableX(f.gridXMajor), g->enableYMin(f.gridYMinor), g->enableXMin(f.gridXMinor);
                QColor c = f.gridColor.isValid() ? f.gridColor : look_.tokens.border;
                c.setAlphaF(float(c.alphaF() * f.gridOpacity));
                const Qt::PenStyle st = f.gridDash == ChartFormat::Dash::Dash ? Qt::DashLine : f.gridDash == ChartFormat::Dash::Dot ? Qt::DotLine : Qt::SolidLine;
                g->setMajorPen(c, f.gridWidth, st);
                QColor mc = c;
                mc.setAlphaF(float(c.alphaF() * 0.6));
                g->setMinorPen(mc, std::max(0.5, f.gridWidth * 0.5), st);
            }
        // constant and target lines
        for (QwtPlotItem* it : p->itemList(QwtPlotItem::Rtti_PlotMarker))
            if (it->title().text().startsWith(QLatin1String("eda:ref"))) {
                it->detach();
                delete it;
            }
        for (const auto& r : f.refLines) {
            using K = ChartFormat::RefLine::Kind;
            if (r.kind != K::Constant && r.kind != K::Target) continue;  // mean and median need the chart's own values
            auto* m = new QwtPlotMarker(QStringLiteral("eda:ref"));
            m->setLineStyle(QwtPlotMarker::HLine);
            m->setYValue(r.value);
            m->setLinePen(r.kind == K::Target ? look_.tokens.text : look_.tokens.muted, r.kind == K::Target ? 1.5 : 1, r.kind == K::Target ? Qt::DashLine : Qt::SolidLine);
            QwtText label(r.label.isEmpty() ? (r.kind == K::Target ? tr("target %1") : QStringLiteral("%1")).arg(QLocale().toString(r.value, 'g', 6)) : r.label);
            label.setColor(look_.tokens.text);
            m->setLabel(label);
            m->setLabelAlignment(Qt::AlignRight | Qt::AlignTop);
            m->attach(p);
        }
        p->replot();
    }
}

void ChartView::setLegend(const std::vector<std::pair<QString, QColor>>& items) {
    legendItems_ = items;
    placeLegend();
}

void ChartView::placeLegend() {
    frameLayout_->removeWidget(legend_);
    if (legendItems_.empty() || look_.legend == plotstyle::Legend::Hidden) {
        legend_->clear();
        legend_->hide();
        return;
    }
    const bool right = look_.legend == plotstyle::Legend::Right;
    QStringList parts;
    for (const auto& [name, color] : legendItems_)
        parts << QStringLiteral("<span style=\"color:%1\">&#9632;</span>&nbsp;%2").arg(color.name(), name.toHtmlEscaped());
    legend_->setText(parts.join(right ? QStringLiteral("<br>") : QStringLiteral("&nbsp;&nbsp;&nbsp;")));
    legend_->setFont(look_.legendFont);
    legend_->setStyleSheet(QStringLiteral("color: %1;").arg(look_.tokens.text.name()));
    legend_->setWordWrap(!right);
    if (look_.legend == plotstyle::Legend::Top) frameLayout_->addWidget(legend_, 0, 0, 1, 2);
    else if (look_.legend == plotstyle::Legend::Bottom) frameLayout_->addWidget(legend_, 2, 0, 1, 2);
    else frameLayout_->addWidget(legend_, 1, 1, Qt::AlignTop);
    legend_->show();
}

QString ChartView::legendText() const { return legend_->isHidden() ? QString() : legend_->text(); }

void ChartView::setContent(QWidget* w) {
    if (content_) {
        frameLayout_->removeWidget(content_);
        content_->deleteLater();
    }
    content_ = w;
    frameLayout_->addWidget(w, 1, 0);
}

QString ChartView::badgeText() const { return badge_->text(); }

void ChartView::setBadge(const data::charts::SamplingInfo& info) {
    badge_->setText((info.reduced ? QStringLiteral("◐ ") : QStringLiteral("● ")) + QString::fromStdString(info.method));
    // a summary (bins, envelope, sample) is information, not a warning: sky; every row drawn: green
    badge_->setProperty("severity", info.reduced ? "info" : "success");
}

bool ChartView::isTime(const std::string& column) const {
    for (const auto& c : dataset_.columns) {
        if (c.name == column) return c.type.rfind("TIMESTAMP", 0) == 0 || c.type == "DATE";
    }
    return false;
}

std::vector<std::string> ChartView::numericColumns(bool includeTime) const {
    static const char* kinds[] = {"TINYINT", "SMALLINT", "INTEGER", "BIGINT", "HUGEINT", "FLOAT", "DOUBLE", "REAL",
                                  "UTINYINT", "USMALLINT", "UINTEGER", "UBIGINT"};
    std::vector<std::string> out;
    for (const auto& c : dataset_.columns) {
        bool num = c.type.rfind("DECIMAL", 0) == 0;
        for (const char* k : kinds) num = num || c.type == k;
        if (num || (includeTime && (c.type.rfind("TIMESTAMP", 0) == 0 || c.type == "DATE"))) out.push_back(c.name);
    }
    return out;
}

void ChartView::runQuery(const QString& name, Query query, std::function<void()> apply, std::function<void(const QString&)> failed) {
    const std::uint64_t gen = ++generation_[name];
    // v1.5 Z3: a superseded request (a zoom or pan step overtaken by the next) is cancelled, not left to run:
    // the interactive lane would otherwise work through every stale window before the one on screen
    if (const auto it = pending_.find(name); it != pending_.end()) services_.jobs->cancel(it->second);
    ++busy_;
    auto timer = std::make_shared<QElapsedTimer>();
    timer->start();
    auto db = services_.database;
    QPointer<ChartView> self(this);
    pending_[name] = services_.jobs->submit(
        name, JobLane::Interactive,
        [db, query](JobContext& ctx) -> Status {
            EDA_ASSIGN_OR_RETURN(data::Connection conn, data::Connection::connect(db));
            data::ExecuteOptions ex;
            ex.token = &ctx.token();
            ex.stage = "Chart";
            return query(conn, ex);
        },
        [self, name, gen, timer, apply, failed](const JobSnapshot& snap) {
            if (!self) return;
            --self->busy_;
            if (gen != self->generation_[name]) return;  // superseded by a newer request
            self->pending_.erase(name);
            if (snap.state == JobState::Completed) {
                QElapsedTimer paint;
                paint.start();
                apply();
                self->lastPaintMs_ = double(paint.nsecsElapsed()) / 1e6;
                self->lastQueryMs_ = snap.runMs;
                self->lastQueueMs_ = snap.queuedMs;
                self->lastMs_ = double(timer->nsecsElapsed()) / 1e6;
                ++self->renders_;
                emit self->rendered();
            } else if (failed) {
                failed(snap.state == JobState::Failed ? QString::fromStdString(snap.error) : tr("cancelled"));
            } else if (snap.state == JobState::Failed) {
                self->badge_->setText(tr("Query failed: %1").arg(QString::fromStdString(snap.error)));
                self->badge_->setProperty("severity", "danger");
            }
        });
}

void ChartView::setCompact(bool on, bool controlsToo) {
    if (controlsToo)
        for (int i = 0; i < controls_->count(); ++i)
            if (QWidget* w = controls_->itemAt(i)->widget()) w->setVisible(!on);
    if (maxBtn_) maxBtn_->setVisible(!on);
    title_->setVisible(!on);  // the tile's own title names the chart
    // the header's buttons show their icon only (their names stay for screen readers and tooltips)
    for (const char* name : {"chartExplain", "chartStyle", "chartExport"})
        if (auto* b = findChild<QToolButton*>(QLatin1String(name), Qt::FindDirectChildrenOnly)) {
            if (b->accessibleName().isEmpty()) b->setAccessibleName(b->text());
            if (b->toolTip().isEmpty()) b->setToolTip(b->text());
            b->setToolButtonStyle(on ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
        }
}

ChartView::~ChartView() {
    if (maximised_) setMaximised(false);  // a closed chart gives the panels back
}

void ChartView::setMaximised(bool on) {
    if (on == maximised_) return;
    maximised_ = on;
    if (on) {
        if (auto* mw = qobject_cast<QMainWindow*>(window())) {
            for (QDockWidget* d : mw->findChildren<QDockWidget*>(Qt::FindDirectChildrenOnly)) {
                if (d->isVisible() && !d->isFloating()) {
                    hiddenDocks_.emplace_back(d);
                    d->hide();
                }
            }
        }
    } else {
        for (const QPointer<QWidget>& d : hiddenDocks_)
            if (d) d->show();
        hiddenDocks_.clear();
    }
    if (maxBtn_) {
        const QSignalBlocker block(maxBtn_);
        maxBtn_->setChecked(on);
        icons::set(maxBtn_, on ? QStringLiteral("minimize-2") : QStringLiteral("maximize-2"));
        maxBtn_->setAccessibleName(on ? tr("Restore panels") : tr("Maximise chart"));
    }
}

bool ChartView::exportImage(const QString& path) {
    settle();
    const bool svg = path.endsWith(QStringLiteral(".svg"), Qt::CaseInsensitive);
    if (QwtPlot* plot = exportPlot()) {
        QwtPlotRenderer r;
        r.setDiscardFlag(QwtPlotRenderer::DiscardBackground, false);
        // a chart in a tab that was never shown has no size yet: export at 800 x 500 px then
        QSize px = plot->size();
        if (px.width() < 50 || px.height() < 50) px = QSize(800, 500);
        const QSizeF mm(px.width() * 25.4 / 96.0, px.height() * 25.4 / 96.0);
        // As QwtPlotRenderer::renderDocument does, but into memory: it does not report a full disk.
        const QRectF rect(0.0, 0.0, mm.width() / 25.4 * 96.0, mm.height() / 25.4 * 96.0);
        QByteArray bytes;
        QBuffer buf(&bytes);
        buf.open(QIODevice::WriteOnly);
        if (svg) {
            QSvgGenerator gen;
            gen.setTitle(plot->title().text());
            gen.setOutputDevice(&buf);
            gen.setResolution(96);
            gen.setViewBox(rect);
            QPainter p(&gen);
            r.render(plot, &p, rect);
            p.end();
        } else {
            QImage img(rect.toRect().size(), QImage::Format_ARGB32);
            img.setDotsPerMeterX(qRound(96 / 0.0254));
            img.setDotsPerMeterY(qRound(96 / 0.0254));
            img.fill(look_.background);  // transparent when the style says so
            QPainter p(&img);
            r.render(plot, &p, rect.toRect());
            p.end();
            if (!img.save(&buf, "PNG")) return false;
        }
        return !bytes.isEmpty() && saveFile(path, bytes).isOk();
    }
    QWidget* w = exportWidget();
    if (!w) return false;
    if (w->width() < 50 || w->height() < 50) w->resize(800, 500);
    if (svg) {
        QByteArray bytes;
        QBuffer buf(&bytes);
        buf.open(QIODevice::WriteOnly);
        QSvgGenerator gen;
        gen.setOutputDevice(&buf);
        gen.setSize(w->size());
        gen.setViewBox(QRect(QPoint(0, 0), w->size()));
        QPainter p(&gen);
        w->render(&p);
        p.end();
        return !bytes.isEmpty() && saveFile(path, bytes).isOk();
    }
    QByteArray bytes;
    QBuffer buf(&bytes);
    buf.open(QIODevice::WriteOnly);
    const bool made = w->grab().save(&buf, "PNG");
    return made && saveFile(path, bytes).isOk();
}

bool ChartView::exportData(const QString& path) {
    QByteArray bytes;
    QBuffer buf(&bytes);
    if (!buf.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
    QTextStream out(&buf);
    out << QString::fromStdString(eda::csvText("# " + badgeText().toStdString())) << "\n";  // what the rows are (aggregate / sample)
    if (!writeCsv(out)) return false;
    out.flush();
    return saveFile(path, bytes).isOk();
}

QString ChartView::title() const { return title_->text(); }

QByteArray ChartView::pngBytes() {
    settle();
    // Reports are for print: always the light theme. Switched back below, before the event loop can paint.
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    const bool wasDark = isDarkTheme();
    const ThemeMode mode = currentThemeMode();
    if (wasDark) {
        applyTheme(*app, ThemeMode::Light);
        // plots rebuilt by restyle() are shown by a queued call; only those calls run here
        for (QWidget* c : findChildren<QWidget*>()) QCoreApplication::sendPostedEvents(c, QEvent::MetaCall);
    }
    QImage img;
    if (QwtPlot* plot = exportPlot()) {
        QSize px = plot->size();
        if (px.width() < 50 || px.height() < 50) px = QSize(800, 500);
        img = QImage(px, QImage::Format_ARGB32);
        img.fill(look_.background);  // transparent when the style says so
        QwtPlotRenderer r;
        r.setDiscardFlag(QwtPlotRenderer::DiscardBackground, false);
        r.renderTo(plot, img);
    } else if (QWidget* w = exportWidget()) {
        if (w->width() < 50 || w->height() < 50) w->resize(800, 500);
        img = w->grab().toImage();
    }
    if (wasDark) applyTheme(*app, mode);
    QByteArray bytes;
    if (img.isNull()) return bytes;
    QBuffer buf(&bytes);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "PNG");
    return bytes;
}

QString ChartView::csvText() const {
    QString text;
    QTextStream out(&text);
    if (!writeCsv(out)) return {};
    out.flush();
    return text;
}

void ChartView::contextMenuEvent(QContextMenuEvent* e) {
    QMenu menu(this);
    QAction* ex = menu.addAction(tr("Explain this chart"), this, [this] { explain(false); });
    QAction* next = menu.addAction(tr("What should I check next?"), this, [this] { explain(true); });
    for (QAction* a : {ex, next}) {
        a->setEnabled(explainBtn_->isEnabled() && !explaining_);
        if (!services_.assistant) a->setToolTip(explainBtn_->toolTip());
    }
    menu.setToolTipsVisible(true);
    menu.addSeparator();
    menu.addAction(tr("Export image (PNG or SVG)…"), this, [this] {
        const QString p = QFileDialog::getSaveFileName(this, tr("Export chart"), QString(), tr("PNG image (*.png);;SVG drawing (*.svg)"));
        if (!p.isEmpty()) exportImage(p);
    });
    menu.addAction(tr("Export data behind the chart (CSV)…"), this, [this] {
        const QString p = QFileDialog::getSaveFileName(this, tr("Export chart data"), QString(), tr("CSV (*.csv)"));
        if (!p.isEmpty()) exportData(p);
    });
    menu.exec(e->globalPos());
}

QString ChartView::explanationText() const { return explainCard_->isHidden() ? QString() : explainText_->text(); }

void ChartView::showExplanation(const QString& text, const QString& cited, bool rejected) {
    explainText_->setText(text);
    explainText_->setProperty("state", rejected ? "rejected" : "");
    explainCited_->setText(cited);
    explainCited_->setVisible(!cited.isEmpty());
    explainCard_->show();
}

void ChartView::explain(bool next) {
    if (!services_.assistant || explaining_) return;
    const QString csv = csvText();
    if (csv.isEmpty()) {
        showExplanation(tr("Nothing to explain yet: the chart has no values."), {}, true);
        return;
    }
    explaining_ = true;
    explainBtn_->setEnabled(false);
    nextBtn_->setEnabled(false);
    showExplanation(next ? tr("The Assistant is looking for what to check next…") : tr("The Assistant is reading this chart…"), {}, false);
    const QJsonObject facts = assistant::chartFacts(title().toStdString(), badgeText().toStdString(), csv.toStdString());
    auto backend = services_.assistant;
    auto out = std::make_shared<std::optional<assistant::Explanation>>();
    QPointer<ChartView> self(this);
    services_.jobs->submit(
        next ? tr("What to check next: %1").arg(title()) : tr("Explain chart: %1").arg(title()), JobLane::Assistant,
        [backend, facts, next, out](JobContext& ctx) -> Status {
            auto r = next ? assistant::chartNextChecks(*backend, facts, &ctx.token()) : assistant::explainChart(*backend, facts, &ctx.token());
            if (!r) return r.status();
            *out = std::move(*r);
            return Status::ok();
        },
        [self, out](const JobSnapshot& snap) {
            if (!self) return;
            self->explaining_ = false;
            self->explainBtn_->setEnabled(true);
            self->nextBtn_->setEnabled(true);
            if (snap.state == JobState::Cancelled) {
                self->explainCard_->hide();
                return;
            }
            if (snap.state != JobState::Completed || !*out) {
                self->showExplanation(tr("The Assistant could not answer: %1").arg(QString::fromStdString(snap.error)), {}, true);
                return;
            }
            const assistant::Explanation& e = **out;
            if (!e.shown) {  // A3: never an answer whose numbers are not in the chart
                self->showExplanation(tr("Could not explain this from the values of the chart."), {}, true);
                return;
            }
            QStringList c;
            for (const auto& x : e.cited)
                c << (x.value.empty() ? QString::fromStdString(x.field) : QString::fromStdString(x.field) + QStringLiteral(" = ") + QString::fromStdString(x.value));
            self->showExplanation(QString::fromStdString(e.text), c.isEmpty() ? QString() : tr("From the chart: %1").arg(c.join(QStringLiteral(" · "))), false);
        });
}

}  // namespace eda::ui
