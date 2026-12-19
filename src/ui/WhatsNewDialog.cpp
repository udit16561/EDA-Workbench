#include "ui/WhatsNewDialog.h"

#include "ui/theme/Tokens.h"

#include <QDialogButtonBox>
#include <QFrame>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QVBoxLayout>

namespace eda::ui {

namespace {
constexpr const char* kVersionKey = "app/lastVersion";

struct Item {
    QString what;
    QString where;
};
}  // namespace

bool isFirstStartOfNewVersion(const QString& layoutFile, const QString& version, const QString& tourDoneKey) {
    QSettings st(layoutFile, QSettings::IniFormat);
    const QString last = st.value(kVersionKey).toString();
    const bool usedBefore = !last.isEmpty() || st.value(tourDoneKey).toBool();
    st.setValue(kVersionKey, version);
    return usedBefore && last != version;
}

WhatsNewDialog::WhatsNewDialog(const QString& version, QWidget* parent) : QDialog(parent) {
    setObjectName("whatsNew");
    setWindowTitle(tr("What's new"));
    auto* l = new QVBoxLayout(this);
    l->setSpacing(theme::space::m);
    auto* title = new QLabel(tr("What's new in %1").arg(version), this);
    title->setObjectName("cardTitle");
    l->addWidget(title);

    const std::vector<Item> items = {
        {tr("Start tiles: ten features, each one click away with a sample loaded; an eight-step tour"),
         tr("Start page, or Help > Take the tour")},
        {tr("Customize on every chart, a chart type list, My styles and 8 new chart kinds (Pareto, treemap, funnel, slope…)"),
         tr("Explore > a chart > Customize")},
        {tr("Trend tools: moving average, trend slope, % change, expected range, change points, seasonal pattern"),
         tr("Explore > a line chart > Trends")},
        {tr("Glass Light and Glass Dark, and a theme editor with a live contrast check and .edatheme files"),
         tr("Settings > Appearance > Style, Customize theme…")},
        {tr("Text health: a score and a card per problem in a text column, each with a fix and Improve with Assistant"),
         tr("Discover > Text health")},
        {tr("DBSCAN clusters with a proposed radius from the k-distance curve; DBSCAN or HDBSCAN for similar texts"),
         tr("Discover > Clusters…")},
        {tr("Discover: groups, unusual rows, a map of the rows, text features, log templates"),
         tr("Rail > Discover, or the Discover menu")},
        {tr("Fields filled in from texts, near-duplicate texts, search by meaning"), tr("Discover > Text")},
        {tr("The Assistant: Off, Local (on this PC) or Cloud with your own key, with a preview of what is sent"),
         tr("Settings > AI")},
    };
    auto* list = new QWidget(this);
    auto* ll = new QVBoxLayout(list);
    ll->setContentsMargins(0, 0, 0, 0);
    ll->setSpacing(theme::space::s);
    for (const Item& it : items) {
        auto* row = new QLabel(QStringLiteral("<b>%1</b><br>%2").arg(it.what.toHtmlEscaped(), it.where.toHtmlEscaped()), list);
        row->setTextFormat(Qt::RichText);
        row->setWordWrap(true);
        ll->addWidget(row);
    }
    ll->addStretch();
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(list);
    l->addWidget(scroll, 1);

    auto* note = new QLabel(tr("Help > What's new shows this again."), this);
    note->setObjectName("muted");
    l->addWidget(note);
    auto* buttons = new QDialogButtonBox(this);
    auto* tour = buttons->addButton(tr("Take the tour"), QDialogButtonBox::ActionRole);
    tour->setObjectName("whatsNew.tour");
    auto* close = buttons->addButton(tr("Close"), QDialogButtonBox::RejectRole);
    close->setObjectName("whatsNew.close");
    close->setProperty("primary", true);
    close->setDefault(true);
    connect(tour, &QPushButton::clicked, this, [this] {
        tour_ = true;
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    l->addWidget(buttons);
    resize(fontMetrics().averageCharWidth() * 72, fontMetrics().height() * 22);
}

}  // namespace eda::ui
