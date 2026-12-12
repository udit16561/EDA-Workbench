#include "ui/EnergyPackSettings.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QVBoxLayout>

#include <cstdlib>

namespace eda::ui {

namespace energy = data::rules::energy;

namespace {
// The keys of v0.1.1 projects: their values are kept, but only used once the pack is switched on.
constexpr const char* kEnabled = "pack.energy";
constexpr const char* kRated = "rated_power_kw";
constexpr const char* kColumnKeys[EnergyPackSettings::kColumnCount] = {"role.wind_speed", "role.power", "role.direction", "role.status"};
}  // namespace

EnergyPackSettings::EnergyPackSettings(const energy::Settings& current, const std::optional<data::DatasetInfo>& dataset, QWidget* parent)
    : QWidget(parent), current_(current) {
    auto* layout = new QVBoxLayout(this);
    enabled_ = new QCheckBox(tr("Energy pack"), this);
    enabled_->setObjectName("pack.energy");
    enabled_->setChecked(current.enabled);
    layout->addWidget(enabled_);
    auto* hint = new QLabel(tr("Extra data checks and chart defaults for energy production data."), this);
    hint->setObjectName("muted");
    hint->setWordWrap(true);
    layout->addWidget(hint);

    options_ = new QWidget(this);
    auto* form = new QFormLayout(options_);
    rated_ = new QDoubleSpinBox(options_);
    rated_->setObjectName("pack.energy.rated");
    rated_->setRange(0, 50000);
    rated_->setDecimals(0);
    rated_->setSingleStep(100);
    rated_->setSuffix(tr(" kW"));
    rated_->setSpecialValueText(tr("Estimate from the data"));
    rated_->setValue(current.ratedKw);
    form->addRow(tr("Rated power per unit"), rated_);
    energy::Settings on = current;
    on.enabled = true;  // what would be detected
    const energy::Columns found = dataset ? energy::columns(*dataset, on) : energy::Columns{};
    const std::string chosen[kColumnCount] = {current.wind, current.power, current.direction, current.status};
    const std::string detected[kColumnCount] = {found.wind, found.power, found.direction, found.status};
    const QString labels[kColumnCount] = {tr("Wind speed"), tr("Power"), tr("Wind direction"), tr("Status")};
    for (int i = 0; i < kColumnCount; ++i) {
        auto* box = new QComboBox(options_);
        box->setObjectName(QStringLiteral("pack.energy.%1").arg(QLatin1String(kColumnKeys[i])));
        box->addItem(chosen[i].empty() && !detected[i].empty() ? tr("Automatic (%1)").arg(QString::fromStdString(detected[i])) : tr("Automatic"),
                     QString());
        if (dataset) {
            for (const auto& c : dataset->columns) box->addItem(QString::fromStdString(c.name), QString::fromStdString(c.name));
        }
        const QString name = QString::fromStdString(chosen[i]);
        if (box->findData(name) < 0) box->addItem(name, name);  // keep a choice made for another dataset
        box->setCurrentIndex(box->findData(name));
        form->addRow(labels[i], box);
        columns_[i] = box;
    }
    layout->addWidget(options_);
    layout->addStretch(1);
    options_->setVisible(current.enabled);
    connect(enabled_, &QCheckBox::toggled, options_, &QWidget::setVisible);
}

energy::Settings EnergyPackSettings::settings() const {
    energy::Settings s = current_;
    s.enabled = enabled_->isChecked();
    s.ratedKw = rated_->value();
    std::string* slots_[kColumnCount] = {&s.wind, &s.power, &s.direction, &s.status};
    for (int i = 0; i < kColumnCount; ++i) *slots_[i] = columns_[i]->currentData().toString().toStdString();
    return s;
}

QString EnergyPackSettings::kindLabel(const std::string& kind) {
    if (kind == "power_above_rated") return tr("Power above rated");
    if (kind == "power_without_wind") return tr("Power without wind");
    return {};
}

energy::Settings EnergyPackSettings::load(const std::function<std::string(const std::string&)>& get) {
    energy::Settings s;
    s.enabled = get(kEnabled) == "on";
    s.ratedKw = std::atof(get(kRated).c_str());
    s.wind = get(kColumnKeys[WindSpeed]);
    s.power = get(kColumnKeys[Power]);
    s.direction = get(kColumnKeys[Direction]);
    s.status = get(kColumnKeys[Status]);
    return s;
}

std::vector<std::pair<std::string, std::string>> EnergyPackSettings::save(const energy::Settings& s) {
    return {{kEnabled, s.enabled ? "on" : ""},
            {kRated, s.ratedKw > 0 ? QString::number(s.ratedKw, 'f', 0).toStdString() : std::string()},
            {kColumnKeys[WindSpeed], s.wind},
            {kColumnKeys[Power], s.power},
            {kColumnKeys[Direction], s.direction},
            {kColumnKeys[Status], s.status}};
}

}  // namespace eda::ui
