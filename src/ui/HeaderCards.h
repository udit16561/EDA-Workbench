#pragma once

#include <QHeaderView>

#include <optional>
#include <set>
#include <string>

#include "data/catalog/ColumnProfile.h"

namespace eda::ui {

// Column types as the user knows them: "number", "whole number", "text", "date-time", ... (the
// engine's names stay in tooltips and Diagnostics).
QString friendlyColumnType(const std::string& engineType);

// Column header cards for the data grid (Phase 1): each section shows the column name, its type,
// the missing share and a mini histogram (numeric/time columns, from a bounded sample). Before
// the profile arrives the section shows the name and type only. Colours come from the tokens.
class HeaderCards : public QHeaderView {
    Q_OBJECT
public:
    explicit HeaderCards(QWidget* parent = nullptr);

    void setProfiles(std::optional<data::ColumnProfiles> profiles);
    bool hasProfiles() const { return profiles_.has_value(); }
    const data::ColumnProfile* profile(int logicalIndex) const;
    // Phase U: columns the user marked as free text (project setting text_columns) show
    // "free text" as their type; unmarked columns that look like text say so in the tooltip.
    void setTextColumns(std::set<std::string> names);
    bool isTextColumn(const std::string& name) const { return textColumns_.count(name) > 0; }
    // The type line drawn under the column name (for tests and the gallery).
    QString typeLine(int logicalIndex) const;

protected:
    void paintSection(QPainter* painter, const QRect& rect, int logicalIndex) const override;
    QSize sectionSizeFromContents(int logicalIndex) const override;
    bool event(QEvent* e) override;

private:
    int cardHeight() const;
    std::optional<data::ColumnProfiles> profiles_;
    std::set<std::string> textColumns_;
};

}  // namespace eda::ui
