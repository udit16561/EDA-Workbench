#include "ui/ChartGallery.h"

#include <QDialogButtonBox>
#include <QPushButton>
#include <QLabel>
#include <QScrollArea>
#include <QToolButton>
#include <QVBoxLayout>

#include "ui/FlowLayout.h"
#include "ui/Icons.h"
#include "ui/charts/GalleryChart.h"
#include "ui/theme/Tokens.h"

namespace eda::ui {

using data::charts::GalleryKind;
using data::charts::GallerySpec;

namespace {
std::vector<std::string> measures(const data::rules::Roles& r) {
    std::vector<std::string> out;
    for (const auto& v : r.values)
        if (v != r.time) out.push_back(v);
    return out;
}
std::string firstCategory(const data::rules::Roles& r) {
    if (!r.categories.empty()) return r.categories.front();
    return r.entity;
}
}  // namespace

std::optional<GallerySpec> defaultGallerySpec(GalleryKind kind, const data::rules::Roles& r, QString* why) {
    auto no = [&](const QString& reason) -> std::optional<GallerySpec> {
        if (why) *why = reason;
        return std::nullopt;
    };
    const auto nums = measures(r);
    GallerySpec s;
    s.kind = kind;
    switch (kind) {
        case GalleryKind::Line:
        case GalleryKind::Area:
        case GalleryKind::Combo:
            s.x = r.time.empty() ? firstCategory(r) : r.time;
            if (s.x.empty()) return no(QObject::tr("Needs a time or category column."));
            if (nums.empty()) return no(QObject::tr("Needs a number column."));
            s.measures = {nums[0]};
            if (kind == GalleryKind::Combo) {
                if (nums.size() < 2) return no(QObject::tr("Needs two number columns (bars and a line)."));
                s.measures.push_back(nums[1]);
            }
            s.agg = "avg";
            break;
        case GalleryKind::Column:
        case GalleryKind::Pie:
        case GalleryKind::Donut:
        case GalleryKind::Waterfall:
            s.x = firstCategory(r);
            if (s.x.empty()) return no(QObject::tr("Needs a category column."));
            // pies and donuts show shares of the rows; a sum of the first number is rarely a share
            if (kind == GalleryKind::Pie || kind == GalleryKind::Donut) s.topN = 8;
            else if (!nums.empty()) s.measures = {nums[0]};  // none: number of rows
            break;
        case GalleryKind::Radar:
            s.x = firstCategory(r);
            if (s.x.empty()) return no(QObject::tr("Needs a category column."));
            if (nums.size() < 3) return no(QObject::tr("Needs at least three number columns (one per spoke)."));
            s.measures.assign(nums.begin(), nums.begin() + static_cast<std::ptrdiff_t>(std::min<std::size_t>(nums.size(), 6)));
            s.agg = "avg";
            s.topN = 8;
            break;
        case GalleryKind::Bubble:
            s.x = firstCategory(r);
            if (s.x.empty()) return no(QObject::tr("Needs a category column (one bubble per category)."));
            if (nums.size() < 3) return no(QObject::tr("Needs three number columns (x, y and size)."));
            s.measures = {nums[0], nums[1], nums[2]};
            s.agg = "avg";
            break;
        case GalleryKind::Rose: {
            const auto angles = angleColumns(r);
            if (angles.empty()) return no(QObject::tr("Needs a direction in degrees (a column named like direction, angle or heading)."));
            s.x = angles.front();
            for (const auto& n : nums)
                if (n != s.x) {
                    s.roseValue = n;
                    break;
                }
            break;
        }
        case GalleryKind::Kpi:
            if (!nums.empty()) s.measures = {nums[0]};
            s.x = r.time;  // the sparkline, when there is a time column
            break;
        // v1.4 S1
        case GalleryKind::StepLine:
        case GalleryKind::RangeArea:
        case GalleryKind::DualLine:
            s.x = r.time.empty() ? firstCategory(r) : r.time;
            if (s.x.empty()) return no(QObject::tr("Needs a time or category column."));
            if (nums.empty()) return no(QObject::tr("Needs a number column."));
            s.measures = {nums[0]};
            if (kind == GalleryKind::DualLine) {
                if (nums.size() < 2) return no(QObject::tr("Needs two number columns (one per axis)."));
                s.measures.push_back(nums[1]);
            }
            s.agg = "avg";
            break;
        case GalleryKind::Slope: {
            if (r.time.empty()) return no(QObject::tr("Needs a time column (the first and the last period)."));
            const std::string cat = firstCategory(r);
            if (cat.empty()) return no(QObject::tr("Needs a category column (one line per category)."));
            if (nums.empty()) return no(QObject::tr("Needs a number column."));
            s.x = r.time;
            s.split = cat;
            s.measures = {nums[0]};
            s.agg = "avg";
            break;
        }
        case GalleryKind::Histogram: {
            std::vector<std::string> all = nums;
            if (all.empty()) return no(QObject::tr("Needs a number column."));
            s.x = all[0];  // number of rows per bin
            break;
        }
        case GalleryKind::Pareto:
        case GalleryKind::Treemap:
        case GalleryKind::Funnel:
            s.x = firstCategory(r);
            if (s.x.empty()) return no(QObject::tr("Needs a category column."));
            if (!nums.empty() && kind != GalleryKind::Pareto) s.measures = {nums[0]};  // a Pareto counts rows by default
            s.topN = kind == GalleryKind::Funnel ? 8 : 20;
            break;
    }
    return s;
}

const std::vector<GalleryGroup>& galleryGroups() {
    using K = GalleryKind;
    static const std::vector<GalleryGroup> g = {
        {QObject::tr("Compare"), QObject::tr("Which is larger?"),
         {{K::Column, QObject::tr("Column / bar"), QObject::tr("A value per category: grouped, stacked or 100 %, sorted, top N and Other.")},
          {ChartKind::Bars, QObject::tr("Bars per category"), QObject::tr("Rows and the mean of a value per category, with missing values shown.")},
          {K::Radar, QObject::tr("Radar"), QObject::tr("Several measures per category, each scaled from its minimum to its maximum.")},
          {K::Kpi, QObject::tr("KPI card"), QObject::tr("One number, its change against the previous period and a sparkline.")},
          {K::Pareto, QObject::tr("Pareto"), QObject::tr("Categories from largest to smallest, with the running share of the total.")},
          {K::Funnel, QObject::tr("Funnel"), QObject::tr("Stages from largest to smallest, with the share kept from the first.")},
          {ChartKind::Crosstab, QObject::tr("Crosstab"), QObject::tr("Rows for each pair of two categories.")}}},
        {QObject::tr("Trend"), QObject::tr("How does it change over time?"),
         {{K::Line, QObject::tr("Line"), QObject::tr("A value per time bucket or category; straight, stepped or smoothed, with markers.")},
          {K::Area, QObject::tr("Area"), QObject::tr("Like a line, filled; stacked or 100 % with a split.")},
          {K::Combo, QObject::tr("Combo"), QObject::tr("Columns and a line on a second y axis.")},
          {K::StepLine, QObject::tr("Step line"), QObject::tr("A value that holds until it changes (levels, settings, prices).")},
          {K::RangeArea, QObject::tr("Range area"), QObject::tr("The average with the band from the smallest to the largest row of each period.")},
          {K::DualLine, QObject::tr("Dual-axis line"), QObject::tr("Two values over time, each on its own y axis.")},
          {K::Slope, QObject::tr("Slope"), QObject::tr("Each category from the first period to the last: which rose, which fell.")},
          {ChartKind::TimeSeries, QObject::tr("Time series explorer"), QObject::tr("Every row over time, zoom and pan, with events and selection.")},
          {ChartKind::Calendar, QObject::tr("Calendar heatmap"), QObject::tr("A value per day, laid out as a calendar.")}}},
        {QObject::tr("Part-to-whole"), QObject::tr("What share is each part?"),
         {{K::Pie, QObject::tr("Pie"), QObject::tr("Shares of a total: the top 8 and Other, with percentages.")},
          {K::Donut, QObject::tr("Donut"), QObject::tr("A pie with the total in the centre.")},
          {K::Waterfall, QObject::tr("Waterfall"), QObject::tr("How each category adds to the running total.")},
          {K::Treemap, QObject::tr("Treemap"), QObject::tr("Shares of a total as nested rectangles: many categories at once.")}}},
        {QObject::tr("Distribution"), QObject::tr("How are the values spread?"),
         {{ChartKind::Histogram, QObject::tr("Histogram"), QObject::tr("How the values of one column are spread.")},
          {K::Histogram, QObject::tr("Histogram with density"), QObject::tr("Rows per bin with a smooth density curve over them.")},
          {ChartKind::Box, QObject::tr("Box / violin"), QObject::tr("Quartiles and outliers per group.")},
          {ChartKind::Missing, QObject::tr("Missing values"), QObject::tr("Where values are missing, per column.")}}},
        {QObject::tr("Relationship"), QObject::tr("Do two values move together?"),
         {{ChartKind::Density, QObject::tr("Scatter / density"), QObject::tr("One value against another, as points or density.")},
          {K::Bubble, QObject::tr("Bubble"), QObject::tr("x, y and size per category.")},
          {ChartKind::Correlation, QObject::tr("Correlation"), QObject::tr("The correlation of every pair of number columns.")},
          {ChartKind::ScatterMatrix, QObject::tr("Scatter matrix"), QObject::tr("Every pair of a few number columns.")},
          {ChartKind::SmallMultiples, QObject::tr("Small multiples"), QObject::tr("The same chart once per group.")}}},
        {QObject::tr("Direction"), QObject::tr("Where does it point?"),
         {{K::Rose, QObject::tr("Rose chart"), QObject::tr("Rows per direction sector (8 to 36), stacked by value classes; north up, clockwise.")},
          {ChartKind::Polar, QObject::tr("Polar chart"), QObject::tr("The share of rows per angle.")}}},
    };
    return g;
}

ChartGalleryDialog::ChartGalleryDialog(const data::rules::Roles& roles, QWidget* parent) : QDialog(parent) {
    setObjectName("chartGallery");
    setWindowTitle(tr("Add a chart"));
    auto* body = new QWidget;
    auto* bl = new QVBoxLayout(body);
    bl->setContentsMargins(theme::space::l, theme::space::m, theme::space::l, theme::space::m);
    bl->setSpacing(theme::space::s);
    for (const GalleryGroup& g : galleryGroups()) {
        if (bl->count() > 0) bl->addSpacing(theme::space::m);  // groups apart, tiles of a group together
        auto* head = new QLabel(g.name.toUpper(), body);
        head->setObjectName("sectionHeader");
        auto* q = new QLabel(g.question, body);
        q->setObjectName("muted");
        bl->addWidget(head);
        bl->addWidget(q);
        auto* flow = new FlowLayout(theme::space::s);
        for (const GalleryTile& t : g.tiles) {
            auto* b = new QToolButton(body);
            b->setText(t.title);
            b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            b->setProperty("galleryTile", true);
            b->setMinimumWidth(fontMetrics().averageCharWidth() * 24);
            QString why;
            std::optional<GallerySpec> spec;
            bool possible = true;
            if (const auto* k = std::get_if<GalleryKind>(&t.kind)) {
                b->setObjectName(QStringLiteral("gallery.%1").arg(QString::fromLatin1(data::charts::galleryKindId(*k))));
                spec = defaultGallerySpec(*k, roles, &why);
                possible = spec.has_value();
            } else {
                const ChartKind ck = std::get<ChartKind>(t.kind);
                b->setObjectName(QStringLiteral("gallery.chart.%1").arg(int(ck)));
                possible = chartPossible(ck, roles);
                if (!possible) why = tr("The dataset has no columns of the kind this chart needs.");
            }
            b->setAccessibleName(t.title);
            b->setAccessibleDescription(t.text);
            b->setEnabled(possible);
            if (possible) {
                b->setToolTip(t.text);
            } else {
                icons::set(b, QStringLiteral("lock"));
                b->setToolTip(tr("Locked: %1\n%2").arg(why, t.text));
            }
            connect(b, &QToolButton::clicked, this, [this, kind = t.kind, spec] {
                chosen_ = kind;
                spec_ = spec;
                accept();
            });
            flow->addWidget(b);
        }
        bl->addLayout(flow);
    }
    bl->addStretch(1);
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(body);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    // Cancel is not the dialog's action: no primary styling (the tiles are the choice)
    buttons->button(QDialogButtonBox::Cancel)->setAutoDefault(false);
    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(0, 0, 0, theme::space::m);
    l->addWidget(scroll, 1);
    auto* bb = new QHBoxLayout;
    bb->setContentsMargins(theme::space::l, 0, theme::space::l, 0);
    bb->addWidget(buttons);
    l->addLayout(bb);
    resize(fontMetrics().averageCharWidth() * 110, fontMetrics().height() * 34);
}

}  // namespace eda::ui
