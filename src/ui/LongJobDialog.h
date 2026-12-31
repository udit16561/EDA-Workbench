#pragma once

// v1.5 Z1b: the low-spec guard. Before an operation the cost model (core/WorkPlanner.h) puts over 30 s, or over
// 70 % of the engine's memory, the user chooses how to run it: a quick answer from a sample now, the exact run in
// the background (pause, resume, time left in the Jobs panel), a smaller dataset version, converting a text file
// first, or not at all. The best choice is preselected and the reason (battery, disk) is shown.

#include <QDialog>

#include <optional>

#include "core/WorkPlanner.h"

class QButtonGroup;
class QCheckBox;
class QSpinBox;

namespace eda::ui {

inline constexpr const char* kDontAskUnderMinutesKey = "jobs/dont_ask_under_minutes";  // 0 = always ask
inline constexpr const char* kLowSpecModeKey = "engine/low_spec_mode";                 // read at start-up

class LongJobDialog : public QDialog {
    Q_OBJECT
public:
    // what: "Quality checks", "Audit", ... ; the choices offered follow plan::advise().
    LongJobDialog(const QString& what, const plan::Estimate& estimate, const plan::Shape& shape, const plan::Machine& machine,
                  std::uint64_t smallerRows, QWidget* parent = nullptr);
    plan::Choice choice() const;
    // 0 when the box is unchecked.
    int dontAskUnderMinutes() const;

private:
    QButtonGroup* group_ = nullptr;
    QCheckBox* dontAsk_ = nullptr;
    QSpinBox* minutes_ = nullptr;
};

// The rows a "Make it smaller" version keeps: a tenth of the rows, at most 10 million, at least the quick sample.
std::uint64_t smallerRowsFor(std::uint64_t rows, std::uint64_t quickRows);

// Shows the dialog when plan::shouldAsk() says so (the setting is read from and saved to `settingsFile`).
// Returns Background when nothing needs asking, nullopt when the user cancelled.
std::optional<plan::Choice> askBeforeLongJob(QWidget* parent, const QString& settingsFile, const QString& what, plan::Op op,
                                             const plan::Shape& shape, plan::Machine machine);

}  // namespace eda::ui
