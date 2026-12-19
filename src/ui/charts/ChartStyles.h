#pragma once
// v1.4 S1 "My styles": named chart formats of this user (not of a project). A style keeps the look only (no
// titles, hidden series or highlighted ranges); it can be applied to any chart, be the default of a chart
// kind (new charts of that kind open with it) and be exported or imported as JSON, read strictly.
#include "ui/charts/ChartFormat.h"

#include <QString>
#include <QStringList>

#include <map>
#include <optional>
#include <vector>

namespace eda::ui {

class ChartStyles {
public:
    struct Style {
        QString name;
        ChartFormat format;
    };
    static ChartStyles& instance();
    void setFile(const QString& path);  // the user's file; loads it (a broken file: no styles, kept on disk)
    const std::vector<Style>& styles() const { return styles_; }
    QStringList names() const;
    std::optional<ChartFormat> style(const QString& name) const;
    void save(const QString& name, const ChartFormat& format);  // replaces one with the same name
    void remove(const QString& name);
    // kind: GalleryChart "gallery:<id>", other charts their class name
    void setDefault(const QString& kind, const QString& name);  // "" removes it
    QString defaultName(const QString& kind) const;
    std::optional<ChartFormat> defaultFor(const QString& kind) const;

    // Import adds or replaces styles by name; any unknown key, wrong type or unknown value refuses the whole file.
    bool importFile(const QString& path, QString* error, int* count = nullptr);
    bool exportFile(const QString& path, const QStringList& names, QString* error) const;
    static bool parse(const QByteArray& json, std::vector<Style>* out, QString* error);
    static QByteArray serialize(const std::vector<Style>& styles);

    static ChartFormat lookOnly(ChartFormat f);  // what a style keeps
    static ChartFormat applied(const ChartFormat& style, const ChartFormat& own);  // style + the chart's own titles

private:
    void write() const;
    QString file_;
    std::vector<Style> styles_;
    std::map<QString, QString> defaults_;
};

}  // namespace eda::ui
