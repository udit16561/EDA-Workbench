#include "ui/charts/ChartStyles.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <algorithm>

namespace eda::ui {

namespace {
constexpr int kFormatVersion = 1;
constexpr int kMaxStyles = 200;
constexpr qint64 kMaxBytes = 1 << 20;
QString tr(const char* s) { return QCoreApplication::translate("ChartStyles", s); }
}  // namespace

ChartStyles& ChartStyles::instance() {
    static ChartStyles s;
    return s;
}

ChartFormat ChartStyles::lookOnly(ChartFormat f) {
    f.title.clear(), f.subtitle.clear(), f.xTitle.clear(), f.yTitle.clear(), f.y2Title.clear();
    f.hidden.clear(), f.xRanges.clear();
    return f;
}

ChartFormat ChartStyles::applied(const ChartFormat& style, const ChartFormat& own) {
    ChartFormat f = lookOnly(style);
    f.title = own.title, f.subtitle = own.subtitle, f.xTitle = own.xTitle, f.yTitle = own.yTitle, f.y2Title = own.y2Title;
    f.hidden = own.hidden, f.xRanges = own.xRanges;
    return f;
}

QByteArray ChartStyles::serialize(const std::vector<Style>& styles) {
    QJsonArray list;
    for (const Style& s : styles) list.append(QJsonObject{{"name", s.name}, {"format", toJson(lookOnly(s.format))}});
    return QJsonDocument(QJsonObject{{"eda_chart_styles", kFormatVersion}, {"styles", list}}).toJson(QJsonDocument::Indented);
}

bool ChartStyles::parse(const QByteArray& json, std::vector<Style>* out, QString* error) {
    auto fail = [&](const QString& why) {
        if (error) *error = why;
        return false;
    };
    if (json.size() > kMaxBytes) return fail(tr("The file is larger than 1 MB."));
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) return fail(tr("The file is not a chart styles file (not JSON)."));
    const QJsonObject root = doc.object();
    for (auto it = root.begin(); it != root.end(); ++it)
        if (it.key() != "eda_chart_styles" && it.key() != "styles") return fail(tr("Unknown entry \"%1\".").arg(it.key()));
    if (!root["eda_chart_styles"].isDouble() || root["eda_chart_styles"].toInt() != kFormatVersion)
        return fail(tr("The file is not a chart styles file of this version."));
    if (!root["styles"].isArray()) return fail(tr("The file has no list of styles."));
    const QJsonArray list = root["styles"].toArray();
    if (list.size() > kMaxStyles) return fail(tr("The file has more than %1 styles.").arg(kMaxStyles));
    std::vector<Style> styles;
    for (const QJsonValue& v : list) {
        if (!v.isObject()) return fail(tr("A style is not an object."));
        const QJsonObject o = v.toObject();
        if (o.size() != 2 || !o["name"].isString() || !o["format"].isObject()) return fail(tr("A style needs exactly a name and a format."));
        const QString name = o["name"].toString().trimmed();
        if (name.isEmpty() || name.size() > 80) return fail(tr("A style name is empty or longer than 80 characters."));
        const QJsonObject f = o["format"].toObject();
        const ChartFormat format = chartFormatFromJson(f);
        // strict: every key and value must be one the app writes (what it would ignore is refused)
        if (toJson(lookOnly(format)) != f) return fail(tr("Style \"%1\" has an unknown or wrong setting.").arg(name));
        styles.push_back({name, format});
    }
    *out = std::move(styles);
    return true;
}

void ChartStyles::setFile(const QString& path) {
    file_ = path;
    styles_.clear(), defaults_.clear();
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return;
    const QJsonObject root = QJsonDocument::fromJson(f.read(kMaxBytes + 1)).object();
    QJsonObject stylesOnly = root;
    stylesOnly.remove("defaults");
    std::vector<Style> styles;
    if (!parse(QJsonDocument(stylesOnly).toJson(), &styles, nullptr)) return;
    styles_ = std::move(styles);
    const QJsonObject d = root["defaults"].toObject();
    for (auto it = d.begin(); it != d.end(); ++it)
        if (it.value().isString() && style(it.value().toString())) defaults_[it.key()] = it.value().toString();
}

void ChartStyles::write() const {
    if (file_.isEmpty()) return;
    QJsonObject root = QJsonDocument::fromJson(serialize(styles_)).object();
    QJsonObject d;
    for (const auto& [kind, name] : defaults_) d[kind] = name;
    root["defaults"] = d;
    QSaveFile f(file_);
    if (!f.open(QIODevice::WriteOnly)) return;
    f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    f.commit();
}

QStringList ChartStyles::names() const {
    QStringList n;
    for (const Style& s : styles_) n << s.name;
    return n;
}

std::optional<ChartFormat> ChartStyles::style(const QString& name) const {
    for (const Style& s : styles_)
        if (s.name == name) return s.format;
    return std::nullopt;
}

void ChartStyles::save(const QString& name, const ChartFormat& format) {
    const QString n = name.trimmed().left(80);
    if (n.isEmpty()) return;
    auto it = std::find_if(styles_.begin(), styles_.end(), [&](const Style& s) { return s.name == n; });
    if (it != styles_.end()) it->format = lookOnly(format);
    else if (int(styles_.size()) < kMaxStyles) styles_.push_back({n, lookOnly(format)});
    write();
}

void ChartStyles::remove(const QString& name) {
    std::erase_if(styles_, [&](const Style& s) { return s.name == name; });
    std::erase_if(defaults_, [&](const auto& kv) { return kv.second == name; });
    write();
}

void ChartStyles::setDefault(const QString& kind, const QString& name) {
    if (name.isEmpty() || !style(name)) defaults_.erase(kind);
    else defaults_[kind] = name;
    write();
}

QString ChartStyles::defaultName(const QString& kind) const {
    const auto it = defaults_.find(kind);
    return it == defaults_.end() ? QString() : it->second;
}

std::optional<ChartFormat> ChartStyles::defaultFor(const QString& kind) const {
    const QString n = defaultName(kind);
    return n.isEmpty() ? std::nullopt : style(n);
}

bool ChartStyles::importFile(const QString& path, QString* error, int* count) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = tr("The file cannot be read.");
        return false;
    }
    std::vector<Style> in;
    if (!parse(f.read(kMaxBytes + 1), &in, error)) return false;
    for (const Style& s : in) {
        auto it = std::find_if(styles_.begin(), styles_.end(), [&](const Style& o) { return o.name == s.name; });
        if (it != styles_.end()) it->format = s.format;
        else if (int(styles_.size()) < kMaxStyles) styles_.push_back(s);
    }
    if (count) *count = int(in.size());
    write();
    return true;
}

bool ChartStyles::exportFile(const QString& path, const QStringList& names, QString* error) const {
    std::vector<Style> out;
    for (const Style& s : styles_)
        if (names.isEmpty() || names.contains(s.name)) out.push_back(s);
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(serialize(out)) < 0 || !f.commit()) {
        if (error) *error = tr("The file cannot be written.");
        return false;
    }
    return true;
}

}  // namespace eda::ui
