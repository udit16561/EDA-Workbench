#pragma once
// v1.1 A6: the first-start tour of the Assistant's three entry points (Ask Assistant, Explain on a chart,
// Suggestions). A card over the window next to the control it names: Next, Back, Skip tour (Esc).
// Shown once (the window records it in its settings); Help > Take the tour shows it again.

#include <QFrame>
#include <QPointer>
#include <vector>

class QLabel;
class QPushButton;

namespace eda::ui {

class Tour : public QFrame {
    Q_OBJECT
public:
    struct Step {
        QString title, text;
        QPointer<QWidget> target;  // the card is placed next to it (nullptr: centred)
    };
    Tour(std::vector<Step> steps, QWidget* window);

    int step() const { return step_; }
    int stepCount() const { return static_cast<int>(steps_.size()); }
    QPushButton* nextButton() const { return next_; }
    QPushButton* skipButton() const { return skip_; }

signals:
    void finished();  // done or skipped

protected:
    bool eventFilter(QObject* o, QEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;

private:
    void goTo(int step);
    void place();
    void end();

    std::vector<Step> steps_;
    int step_ = 0;
    QLabel* count_ = nullptr;
    QLabel* title_ = nullptr;
    QLabel* text_ = nullptr;
    QPushButton* back_ = nullptr;
    QPushButton* next_ = nullptr;
    QPushButton* skip_ = nullptr;
};

}  // namespace eda::ui
