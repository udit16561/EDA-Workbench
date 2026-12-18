#include "ui/WorkflowRail.h"

#include <QLabel>
#include <QStyle>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

#include "ui/Icons.h"
#include "ui/Theme.h"
#include "ui/theme/Tokens.h"

namespace eda::ui {

namespace {
// What each stage does and, while it is locked, which release brings it.
struct StageText {
    const char* name;
    const char* purpose;
    const char* lockedUntil;  // nullptr: available now
    const char* icon;
};
constexpr StageText kStages[WorkflowRail::kStageCount] = {
    {QT_TRANSLATE_NOOP("eda::ui::WorkflowRail", "Start"), QT_TRANSLATE_NOOP("eda::ui::WorkflowRail", "Import data, try the sample dataset or open a project."), nullptr, "house"},
    {QT_TRANSLATE_NOOP("eda::ui::WorkflowRail", "Import"), QT_TRANSLATE_NOOP("eda::ui::WorkflowRail", "Your datasets and the data grid. Import tables, database files or documents."), nullptr, "table"},
    {QT_TRANSLATE_NOOP("eda::ui::WorkflowRail", "Overview"), QT_TRANSLATE_NOOP("eda::ui::WorkflowRail", "One tile per dataset: rows, columns, time span and completeness."), nullptr, "layout-dashboard"},
    {QT_TRANSLATE_NOOP("eda::ui::WorkflowRail", "Explore"), QT_TRANSLATE_NOOP("eda::ui::WorkflowRail", "Charts of your data: distributions, categories, groups, relationships and time series."), nullptr, "chart-line"},
    {QT_TRANSLATE_NOOP("eda::ui::WorkflowRail", "Discover"), QT_TRANSLATE_NOOP("eda::ui::WorkflowRail", "Structure found without labels: clusters of similar rows, unusual rows and a 2-D map of the rows."), nullptr, "search"},
    {QT_TRANSLATE_NOOP("eda::ui::WorkflowRail", "Stats"), QT_TRANSLATE_NOOP("eda::ui::WorkflowRail", "Statistics: describe columns and run hypothesis tests; the advisor picks the test."), nullptr, "sigma"},
    {QT_TRANSLATE_NOOP("eda::ui::WorkflowRail", "Quality"), QT_TRANSLATE_NOOP("eda::ui::WorkflowRail", "Data checks with evidence: missing values, stuck sensors, gaps and more."), nullptr, "shield-check"},
    {QT_TRANSLATE_NOOP("eda::ui::WorkflowRail", "Label"), QT_TRANSLATE_NOOP("eda::ui::WorkflowRail", "Label events and find label issues."), QT_TRANSLATE_NOOP("eda::ui::WorkflowRail", "v0.2"), "tag"},
    {QT_TRANSLATE_NOOP("eda::ui::WorkflowRail", "Model"), QT_TRANSLATE_NOOP("eda::ui::WorkflowRail", "Model lab with time-aware validation."), QT_TRANSLATE_NOOP("eda::ui::WorkflowRail", "a later release"), "brain"},
};

int idx(WorkflowRail::Stage s) { return static_cast<int>(s); }
}  // namespace

WorkflowRail::WorkflowRail(QWidget* parent) : QWidget(parent) {
    setObjectName("workflowRail");
    setAttribute(Qt::WA_StyledBackground);
    setAccessibleName(tr("Workflow stages"));
    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(0, theme::space::s, 0, theme::space::s);
    l->setSpacing(theme::space::xs);
    for (int i = 0; i < kStageCount; ++i) {
        states_[i] = kStages[i].lockedUntil ? State::Locked : State::NotStarted;
        auto* b = new QToolButton(this);
        b->setObjectName(QStringLiteral("rail.%1").arg(QString::fromLatin1(kStages[i].name).toLower()));
        b->setProperty("railItem", true);
        b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        b->setIconSize({20, 20});
        b->setText(tr(kStages[i].name));
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::TabFocus);
        auto* dot = new QLabel(QStringLiteral("●"), b);
        dot->setObjectName("railBadge");
        dot->hide();
        buttons_[i] = b;
        dots_[i] = dot;
        const auto stage = static_cast<Stage>(i);
        connect(b, &QToolButton::clicked, this, [this, stage] { activate(stage); });
        l->addWidget(b, 0, Qt::AlignHCenter);
        refresh(stage);
    }
    l->addStretch(1);
    updateSize();
    setCurrent(Stage::Start);
    connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, this, [this] {
        updateSize();
        for (int i = 0; i < kStageCount; ++i) refresh(static_cast<Stage>(i));
    });
}

void WorkflowRail::updateSize() {
    const int tiny = theme::sizes().tiny, design = theme::sizes(theme::Appearance{}).tiny;
    QFont label = theme::uiFont();
    label.setPixelSize(tiny);
    label.setWeight(QFont::DemiBold);  // as the active item
    int text = 0;
    for (const QToolButton* b : buttons_) text = std::max(text, QFontMetrics(label).horizontalAdvance(b->text()));
    const int width = std::max(kWidth, text + 14)  /* 8 around the button, 2 x 3 margin */;
    setFixedWidth(width);
    for (int i = 0; i < kStageCount; ++i) {
        buttons_[i]->setFixedSize(width - 8, 54 + 3 * (tiny - design) / 2);
        dots_[i]->move(width - 8 - 16, 4);
    }
}

QToolButton* WorkflowRail::button(Stage stage) const { return buttons_[idx(stage)]; }

QString WorkflowRail::stageName(Stage stage) { return tr(kStages[idx(stage)].name); }

QString WorkflowRail::stageIconName(Stage stage) { return QString::fromLatin1(kStages[idx(stage)].icon); }

QString WorkflowRail::badge(State state) {
    switch (state) {
        case State::Done: return QStringLiteral("✓");
        case State::Issues: return QStringLiteral("⚠");
        case State::Locked:
        case State::NotStarted: break;
    }
    return {};
}

WorkflowRail::State WorkflowRail::state(Stage stage) const { return states_[idx(stage)]; }

bool WorkflowRail::setState(Stage stage, State state) {
    if (states_[idx(stage)] == State::Locked || state == State::Locked) return false;
    states_[idx(stage)] = state;
    refresh(stage);
    return true;
}

void WorkflowRail::unlock(Stage stage) {
    if (states_[idx(stage)] != State::Locked) return;
    states_[idx(stage)] = State::NotStarted;
    refresh(stage);
}

void WorkflowRail::setCurrent(Stage stage) {
    if (states_[idx(stage)] == State::Locked) return;
    current_ = stage;
    for (int i = 0; i < kStageCount; ++i) {
        buttons_[i]->setChecked(i == idx(stage));
        refresh(static_cast<Stage>(i));  // the active item's icon has its own colour
    }
}

void WorkflowRail::activate(Stage stage) {
    const int i = idx(stage);
    if (states_[i] == State::Locked) {
        buttons_[i]->setChecked(false);  // locked: no action, nothing changes
        return;
    }
    if (states_[i] == State::Issues) {
        emit problemsRequested(stage);
        return;
    }
    setCurrent(stage);
    emit stageActivated(stage);
}

void WorkflowRail::refresh(Stage stage) {
    const int i = idx(stage);
    QToolButton* b = buttons_[i];
    const State st = states_[i];
    const bool locked = st == State::Locked;
    QString tip = QStringLiteral("<b>%1</b><br>%2").arg(stageName(stage), tr(kStages[i].purpose));
    switch (st) {
        case State::Locked: tip += QStringLiteral("<br><br>") + tr("Not available yet — arrives in %1.").arg(tr(kStages[i].lockedUntil)); break;
        case State::Done: tip += QStringLiteral("<br><br>") + tr("Done."); break;
        case State::Issues: tip += QStringLiteral("<br><br>") + tr("Issues found — click to see them."); break;
        case State::NotStarted: break;
    }
    b->setToolTip(tip);
    b->setAccessibleDescription(locked ? tr("Not available yet") : badge(st));
    b->setCheckable(!locked);
    b->setProperty("locked", locked);
    // Locked stages: one muted lock icon, no warning colour.
    const theme::FrameTokens& f = theme::frameColors(currentAppearance().frame);
    b->setIcon(icons::get(QString::fromLatin1(locked ? "lock" : kStages[i].icon), locked ? f.muted : stage == current_ ? f.onActive : f.text));
    b->style()->unpolish(b);  // the style sheet uses the property "locked"
    b->style()->polish(b);
    QLabel* dot = dots_[i];
    dot->setVisible(st == State::Done || st == State::Issues);
    dot->setProperty("severity", st == State::Issues ? "warning" : "success");
    dot->style()->unpolish(dot);
    dot->style()->polish(dot);
}

}  // namespace eda::ui
