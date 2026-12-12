#pragma once
// v1.1 C: the chart gallery (Explore > + Chart). Every chart the app draws, grouped by the question it
// answers: Compare, Trend, Part-to-whole, Distribution, Relationship, Direction. A tile adds the chart
// with columns chosen from the column roles (changed afterwards in the chart's own controls); a chart
// the dataset cannot draw shows a lock with the reason.

#include <QDialog>

#include <optional>
#include <variant>
#include <vector>

#include "data/charts/Gallery.h"
#include "data/rules/Rules.h"
#include "ui/charts/ChartBackend.h"

namespace eda::ui {

// A gallery chart with the columns its kind needs, from the roles; nullopt (and why) when there are none.
std::optional<data::charts::GallerySpec> defaultGallerySpec(data::charts::GalleryKind kind, const data::rules::Roles& roles, QString* why = nullptr);

struct GalleryTile {
    std::variant<data::charts::GalleryKind, ChartKind> kind;
    QString title, text;
};
struct GalleryGroup {
    QString name, question;
    std::vector<GalleryTile> tiles;
};
const std::vector<GalleryGroup>& galleryGroups();  // in the order shown

class ChartGalleryDialog : public QDialog {
    Q_OBJECT
public:
    ChartGalleryDialog(const data::rules::Roles& roles, QWidget* parent = nullptr);
    // The tile chosen (after accept()).
    const std::optional<std::variant<data::charts::GalleryKind, ChartKind>>& chosen() const { return chosen_; }
    const std::optional<data::charts::GallerySpec>& spec() const { return spec_; }

private:
    std::optional<std::variant<data::charts::GalleryKind, ChartKind>> chosen_;
    std::optional<data::charts::GallerySpec> spec_;
};

}  // namespace eda::ui
