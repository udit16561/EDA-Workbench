#pragma once

// Workflow rail (v0.1.1, DESIGN_SYSTEM.md "Layout"): a slim 64 px column of icon buttons with the
// label under the icon. The stages match what exists: Start, Import, Overview, Explore, Quality;
// Label and Model are shown locked (one muted lock icon, tooltip says when they arrive) and do
// nothing when clicked, so no visible control lacks a working action. The active stage has a
// violet tint; a small dot shows Done (green) or Issues (amber, a real warning).

#include <QString>
#include <QWidget>

class QLabel;
class QToolButton;

namespace eda::ui {

class WorkflowRail : public QWidget {
    Q_OBJECT
public:
    enum class Stage { Start = 0, Import, Overview, Explore, Discover, Statistics, Quality, Label, Model };
    enum class State { NotStarted, Done, Issues, Locked };
    static constexpr int kStageCount = 9;
    static constexpr int kWidth = 64;  // at 11 pt; it grows with the font size

    explicit WorkflowRail(QWidget* parent = nullptr);

    int count() const { return kStageCount; }
    QToolButton* button(Stage stage) const;
    State state(Stage stage) const;
    // Sets the badge of an available stage. A locked stage stays locked (it has no action yet);
    // returns false in that case.
    bool setState(Stage stage, State state);
    // Unlocks a stage once its feature exists (as NotStarted).
    void unlock(Stage stage);
    // Marks the stage that is on screen (violet tint); does not emit stageActivated.
    void setCurrent(Stage stage);
    Stage current() const { return current_; }
    // Same as clicking the stage's button.
    void activate(Stage stage);

    static QString stageName(Stage stage);
    static QString stageIconName(Stage stage);  // Lucide name while unlocked
    static QString badge(State state);          // ✓ ⚠ or empty (accessible text of the dot)

signals:
    // A usable stage was clicked or activated with the keyboard.
    void stageActivated(eda::ui::WorkflowRail::Stage stage);
    // A stage with the Issues badge was activated: show the Problems list.
    void problemsRequested(eda::ui::WorkflowRail::Stage stage);

private:
    void updateSize();
    void refresh(Stage stage);
    QToolButton* buttons_[kStageCount] = {};
    QLabel* dots_[kStageCount] = {};
    State states_[kStageCount];
    Stage current_ = Stage::Start;
};

}  // namespace eda::ui
