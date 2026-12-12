#include "ui/ProjectSettingsDialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleValidator>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimeZone>
#include <QVBoxLayout>

#include <cmath>
#include <limits>

#include "ui/EnergyPackSettings.h"
#include "ui/HeaderCards.h"

namespace eda::ui {

using data::rules::ColumnRole;

namespace {
enum TableColumn { kName, kType, kRole, kMin, kMax, kTableColumns };
constexpr double kInf = std::numeric_limits<double>::infinity();

QLabel* hintLabel(const QString& text, QWidget* parent) {
    auto* l = new QLabel(text, parent);
    l->setObjectName("muted");
    l->setWordWrap(true);
    return l;
}
}  // namespace

QString ProjectSettingsDialog::roleLabel(ColumnRole role) {
    switch (role) {
        case ColumnRole::None: return tr("Not used");
        case ColumnRole::Timestamp: return tr("Timestamp");
        case ColumnRole::Group: return tr("Group / entity");
        case ColumnRole::Target: return tr("Target");
        case ColumnRole::Measure: return tr("Measure");
        case ColumnRole::Category: return tr("Category");
        case ColumnRole::Text: return tr("Text");
        case ColumnRole::Id: return tr("ID");
    }
    return {};
}

ProjectSettingsDialog::ProjectSettingsDialog(const AnalysisSettings& current, const std::optional<data::DatasetInfo>& dataset,
                                             const data::ColumnProfiles* profiles, QWidget* parent)
    : QDialog(parent), current_(current), dataset_(dataset) {
    setWindowTitle(tr("Project settings"));
    setObjectName("projectSettings");
    tabs_ = new QTabWidget(this);

    // ---- General
    auto* general = new QWidget(this);
    auto* gf = new QFormLayout(general);
    zone_ = new QComboBox(general);
    zone_->setObjectName("settings.timeZone");
    zone_->addItem(tr("Not set (timestamps are UTC)"), QString());
    for (const QByteArray& id : QTimeZone::availableTimeZoneIds()) zone_->addItem(QString::fromUtf8(id), QString::fromUtf8(id));
    const int zi = zone_->findData(current.timeZone);
    zone_->setCurrentIndex(zi >= 0 ? zi : 0);
    gf->addRow(tr("Time zone of the timestamps"), zone_);
    gf->addRow(QString(), hintLabel(tr("Only for data with timestamps in local time: the daylight-saving check then looks for missing and doubled hours."), general));
    tabs_->addTab(general, tr("General"));

    // ---- Columns
    auto* columns = new QWidget(this);
    auto* cl = new QVBoxLayout(columns);
    cl->addWidget(hintLabel(dataset ? tr("What each column of %1 is used for. Change any role that is wrong. Minimum and maximum are optional; values "
                                         "outside them are reported. Choices apply to every dataset of the project with that column.")
                                          .arg(QString::fromStdString(dataset->name))
                                    : tr("Load a dataset to choose its columns."),
                            columns));
    table_ = new QTableWidget(dataset ? int(dataset->columns.size()) : 0, kTableColumns, columns);
    table_->setObjectName("settings.columns");
    table_->setHorizontalHeaderLabels({tr("Column"), tr("Type"), tr("Role"), tr("Minimum"), tr("Maximum")});
    table_->verticalHeader()->hide();
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionMode(QAbstractItemView::NoSelection);
    table_->horizontalHeader()->setSectionResizeMode(kName, QHeaderView::Stretch);
    table_->horizontalHeader()->setSectionResizeMode(kRole, QHeaderView::ResizeToContents);
    if (dataset) {
        // "Automatic" shows what would be used without a choice for that column
        const data::rules::Roles detected = data::rules::detectRoles(*dataset, profiles);
        const data::rules::RoleOverrides chosen = roleOverrides(current);
        for (int r = 0; r < table_->rowCount(); ++r) {
            const auto& c = dataset->columns[std::size_t(r)];
            auto* name = new QTableWidgetItem(QString::fromStdString(c.name));
            name->setToolTip(name->text());
            table_->setItem(r, kName, name);
            table_->setItem(r, kType, new QTableWidgetItem(friendlyColumnType(c.type)));
            auto* box = new QComboBox(table_);
            box->addItem(tr("Automatic (%1)").arg(roleLabel(detected.of(c.name))), QString());
            for (ColumnRole role : {ColumnRole::Timestamp, ColumnRole::Group, ColumnRole::Target, ColumnRole::Measure, ColumnRole::Category,
                                    ColumnRole::Text, ColumnRole::Id, ColumnRole::None})
                if (data::rules::roleAllowed(role, c.type)) box->addItem(roleLabel(role), QString::fromLatin1(data::rules::toString(role)));
            if (const auto it = chosen.find(c.name); it != chosen.end()) {
                const int i = box->findData(QString::fromLatin1(data::rules::toString(it->second)));
                box->setCurrentIndex(i >= 0 ? i : 0);
            }
            table_->setCellWidget(r, kRole, box);
            if (!data::rules::roleAllowed(ColumnRole::Measure, c.type)) continue;
            const auto lim = current.limits.find(c.name);
            for (int col : {int(kMin), int(kMax)}) {
                auto* edit = new QLineEdit(table_);
                edit->setValidator(new QDoubleValidator(edit));
                edit->setPlaceholderText(tr("none"));
                const double v = lim == current.limits.end() ? kInf : col == kMin ? lim->second.first : lim->second.second;
                if (std::isfinite(v)) edit->setText(QLocale().toString(v, 'g', 12));
                table_->setCellWidget(r, col, edit);
            }
        }
    }
    cl->addWidget(table_, 1);
    tabs_->addTab(columns, tr("Columns"));

    // ---- Domain packs
    auto* packs = new QWidget(this);
    auto* pl = new QVBoxLayout(packs);
    pl->addWidget(hintLabel(tr("Optional extras for one field of work. They are off until you switch them on for this project."), packs));
    energy_ = new EnergyPackSettings(current.energy, dataset, packs);
    pl->addWidget(energy_, 1);
    tabs_->addTab(packs, tr("Domain packs"));

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Save)->setDefault(true);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* l = new QVBoxLayout(this);
    l->addWidget(tabs_, 1);
    l->addWidget(buttons);
    resize(760, 520);
}

int ProjectSettingsDialog::rowOf(const std::string& column) const {
    for (int r = 0; r < table_->rowCount(); ++r)
        if (table_->item(r, kName)->text().toStdString() == column) return r;
    return -1;
}

QComboBox* ProjectSettingsDialog::roleBox(const std::string& column) const {
    return qobject_cast<QComboBox*>(table_->cellWidget(rowOf(column), kRole));
}
QLineEdit* ProjectSettingsDialog::minEdit(const std::string& column) const {
    return qobject_cast<QLineEdit*>(table_->cellWidget(rowOf(column), kMin));
}
QLineEdit* ProjectSettingsDialog::maxEdit(const std::string& column) const {
    return qobject_cast<QLineEdit*>(table_->cellWidget(rowOf(column), kMax));
}

AnalysisSettings ProjectSettingsDialog::settings() const {
    AnalysisSettings s = current_;  // choices for columns of other datasets stay
    s.timeZone = zone_->currentData().toString();
    s.energy = energy_->settings();
    if (!dataset_) return s;
    for (int r = 0; r < table_->rowCount(); ++r) {
        const std::string& name = dataset_->columns[std::size_t(r)].name;
        s.roles.erase(name);
        s.textColumns.erase(name);
        const auto role = data::rules::roleFromString(
            qobject_cast<QComboBox*>(table_->cellWidget(r, kRole))->currentData().toString().toStdString());
        if (role == ColumnRole::Text) s.textColumns.insert(name);  // one list for "free text" (also in the header menu)
        else if (role) s.roles[name] = *role;
        auto* lo = qobject_cast<QLineEdit*>(table_->cellWidget(r, kMin));
        auto* hi = qobject_cast<QLineEdit*>(table_->cellWidget(r, kMax));
        if (!lo || !hi) continue;
        bool okLo = false, okHi = false;
        const double min = QLocale().toDouble(lo->text(), &okLo), max = QLocale().toDouble(hi->text(), &okHi);
        s.limits.erase(name);
        if (okLo || okHi) s.limits[name] = {okLo ? min : -kInf, okHi ? max : kInf};
    }
    return s;
}

}  // namespace eda::ui
