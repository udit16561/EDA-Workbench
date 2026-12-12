#include "ui/charts/EventDialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>

namespace eda::ui {
using data::charts::EventSpec;

namespace {
bool isTimeType(const std::string& t) { return t.rfind("TIMESTAMP", 0) == 0 || t == "DATE"; }

void choose(QComboBox* box, const std::string& column) {
    if (const int i = box->findData(QString::fromStdString(column)); i >= 0) box->setCurrentIndex(i);
}
std::string chosen(const QComboBox* box) { return box->currentData().toString().toStdString(); }
}  // namespace

EventDialog::EventDialog(const Services& services, const data::DatasetInfo& series, const std::string& time, const std::string& entity,
                         const EventSpec& current, QWidget* parent)
    : QDialog(parent), services_(services), seriesEntity_(entity) {
    setWindowTitle(tr("Show events"));
    setObjectName("eventDialog");
    for (const auto& c : series.columns)
        if (c.name == time) seriesTimeType_ = c.type;
    auto* lay = new QVBoxLayout(this);
    auto* intro = new QLabel(tr("Marks the events of any dataset with a time column on this chart. Each event is matched to the last row "
                                "of the chart's data at or before it; a later row is never used."),
                             this);
    intro->setWordWrap(true);
    lay->addWidget(intro);
    auto* form = new QFormLayout;
    lay->addLayout(form);
    const auto combo = [this](const char* name) {
        auto* box = new QComboBox(this);
        box->setObjectName(QLatin1String(name));
        return box;
    };
    table_ = combo("eventTable");
    time_ = combo("eventTime");
    end_ = combo("eventEnd");
    label_ = combo("eventLabel");
    entity_ = combo("eventEntity");
    tolerance_ = combo("eventTolerance");
    table_->addItem(tr("(no events)"), -1);
    if (services_.catalog) {
        for (const auto& d : services_.catalog->list()) {
            if (std::none_of(d.columns.begin(), d.columns.end(), [](const auto& c) { return isTimeType(c.type); })) continue;
            tables_.push_back(d);
            table_->addItem(QString::fromStdString(d.name), d.id);
        }
    }
    const std::pair<QString, double> tolerances[] = {{tr("1 minute"), 60},  {tr("10 minutes"), 600}, {tr("1 hour"), 3600},
                                                     {tr("1 day"), 86400}, {tr("No limit"), 0}};
    for (const auto& [text, value] : tolerances) tolerance_->addItem(text, value);
    tolerance_->setCurrentIndex(std::max(0, tolerance_->findData(current.tolerance)));
    tolerance_->setToolTip(tr("An event without a row this close before it is still shown, as a dotted line."));
    form->addRow(tr("Events from"), table_);
    form->addRow(tr("Start time"), time_);
    form->addRow(tr("End time"), end_);
    form->addRow(tr("Text"), label_);
    form->addRow(seriesEntity_.empty() ? tr("Group") : tr("Same as %1").arg(QString::fromStdString(seriesEntity_)), entity_);
    form->addRow(tr("Row at most"), tolerance_);
    form->setRowVisible(entity_, !seriesEntity_.empty());

    note_ = new QLabel(this);
    note_->setObjectName("eventNote");
    note_->setWordWrap(true);
    note_->setProperty("role", "warning");
    lay->addWidget(note_);
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    bb->button(QDialogButtonBox::Ok)->setObjectName("eventOk");
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    lay->addWidget(bb);

    connect(table_, &QComboBox::currentIndexChanged, this, &EventDialog::fillColumns);
    connect(time_, &QComboBox::currentIndexChanged, this, &EventDialog::updateState);
    connect(entity_, &QComboBox::currentIndexChanged, this, &EventDialog::updateState);
    const auto shown = std::find_if(tables_.begin(), tables_.end(), [&](const auto& d) { return d.relation == current.relation; });
    if (shown != tables_.end()) table_->setCurrentIndex(table_->findData(shown->id));
    fillColumns();
    if (shown != tables_.end()) {
        choose(time_, current.time);
        choose(end_, current.end);
        choose(label_, current.label);
        choose(entity_, current.entity);
    }
    updateState();
}

const data::DatasetInfo* EventDialog::table() const {
    const int id = table_->currentData().toInt();
    for (const auto& d : tables_)
        if (d.id == id) return &d;
    return nullptr;
}

void EventDialog::fillColumns() {
    {
        const QSignalBlocker b1(time_), b2(entity_);
        for (QComboBox* box : {time_, end_, label_, entity_}) box->clear();
        for (QComboBox* box : {end_, label_, entity_}) box->addItem(tr("(none)"), QString());
        if (const data::DatasetInfo* d = table()) {
            for (const auto& c : d->columns) {
                const QString n = QString::fromStdString(c.name);
                if (isTimeType(c.type)) {
                    time_->addItem(n, n);
                    end_->addItem(n, n);
                } else {
                    label_->addItem(n, n);
                    entity_->addItem(n, n);
                }
            }
            const auto roles = rolesOf(services_, *d);
            choose(time_, roles.time);
            for (int i = 1; i < end_->count(); ++i) {
                const QString n = end_->itemText(i).toLower();
                if (n != time_->currentText().toLower() && (n.contains("end") || n.contains("stop"))) {
                    end_->setCurrentIndex(i);
                    break;
                }
            }
            if (!roles.texts.empty()) choose(label_, roles.texts.front());
            else if (!roles.categories.empty()) choose(label_, roles.categories.front());
            // only a column with the same name is matched without being asked for
            if (!seriesEntity_.empty()) choose(entity_, seriesEntity_);
        }
    }
    updateState();
}

void EventDialog::updateState() {
    const data::DatasetInfo* d = table();
    for (QComboBox* box : {time_, end_, label_, entity_, tolerance_}) box->setEnabled(d != nullptr);
    QStringList notes;
    if (d) {
        std::string type;
        for (const auto& c : d->columns)
            if (c.name == chosen(time_)) type = c.type;
        const auto zoned = [](const std::string& t) { return t.find("TIME ZONE") != std::string::npos; };
        if (zoned(type) != zoned(seriesTimeType_))
            notes << tr("Only one of the two time columns has a time zone. Times without a zone are read as UTC, so the events may be shifted.");
        if (!seriesEntity_.empty() && chosen(entity_).empty())
            notes << tr("Without a matching column, events are not tied to one %1: the values shown with an event are the mean of all rows at that time.")
                         .arg(QString::fromStdString(seriesEntity_));
    }
    note_->setText(notes.join(QStringLiteral("\n")));
    note_->setVisible(!notes.isEmpty());
}

EventSpec EventDialog::spec() const {
    EventSpec s;
    if (const data::DatasetInfo* d = table()) {
        s.relation = d->relation;
        s.time = chosen(time_);
        s.end = chosen(end_);
        s.label = chosen(label_);
        s.entity = chosen(entity_);
    }
    s.tolerance = tolerance_->currentData().toDouble();
    return s;
}

QString EventDialog::tableName() const { return table() ? table_->currentText() : QString(); }

}  // namespace eda::ui
