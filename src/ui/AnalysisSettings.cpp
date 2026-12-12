#include <QDateTime>
#include <QTimeZone>

#include "ui/Services.h"

namespace eda::ui {

std::pair<std::vector<std::pair<double, double>>, std::vector<std::pair<double, double>>> dstWindows(const QString& timeZone) {
    std::vector<std::pair<double, double>> spring, autumn;
    if (timeZone.isEmpty()) return {spring, autumn};
    const QTimeZone tz(timeZone.toUtf8());
    if (!tz.isValid() || !tz.hasTransitions()) return {spring, autumn};
    const QDateTime from(QDate(1990, 1, 1), QTime(0, 0), QTimeZone::UTC);
    const QDateTime to(QDate(2040, 12, 31), QTime(0, 0), QTimeZone::UTC);
    for (const QTimeZone::OffsetData& t : tz.transitions(from, to)) {
        const qint64 at = t.atUtc.toSecsSinceEpoch();
        const int before = tz.offsetFromUtc(t.atUtc.addSecs(-1));
        const int after = t.offsetFromUtc;
        if (after == before) continue;
        // naive local time = UTC + offset; the hours between the two local readings are skipped
        // (spring) or happen twice (autumn)
        if (after > before) spring.push_back({double(at + before), double(at + after)});
        else autumn.push_back({double(at + after), double(at + before)});
    }
    return {spring, autumn};
}

data::rules::RoleOverrides roleOverrides(const AnalysisSettings& s) {
    data::rules::RoleOverrides out = s.roles;
    for (const auto& c : s.textColumns) out[c] = data::rules::ColumnRole::Text;
    return out;
}

data::rules::Roles rolesOf(const Services& services, const data::DatasetInfo& dataset) {
    const data::ColumnProfiles* profile = nullptr;
    if (services.profiles) {
        const auto it = services.profiles->find(dataset.id);
        if (it != services.profiles->end()) profile = &it->second;
    }
    return data::rules::resolveRoles(dataset, services.analysis ? roleOverrides(*services.analysis) : data::rules::RoleOverrides{}, profile);
}

data::rules::RuleOptions ruleOptions(const AnalysisSettings& s) {
    data::rules::RuleOptions o;
    o.roles = roleOverrides(s);
    o.limits = s.limits;
    o.energy = s.energy;
    auto [spring, autumn] = dstWindows(s.timeZone);
    o.dstSpring = std::move(spring);
    o.dstAutumn = std::move(autumn);
    return o;
}

}  // namespace eda::ui
