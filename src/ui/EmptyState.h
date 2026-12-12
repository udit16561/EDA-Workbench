#pragma once

// Empty state (v0.1.1, DESIGN_SYSTEM.md): one muted icon, one line, at most one action, centred.
// Used instead of large empty boxes. The action is the page's primary button when the page has no
// other content (one primary button per view).

#include <QString>
#include <QWidget>

class QLabel;
class QPushButton;

namespace eda::ui {

class EmptyState : public QWidget {
    Q_OBJECT
public:
    EmptyState(const QString& icon, const QString& text, QWidget* parent = nullptr);
    void setText(const QString& text);
    QString text() const;
    // Shows a button that runs `slot`; an empty label hides the button.
    void setAction(const QString& label, bool primary = true);
    QPushButton* button() const { return button_; }

signals:
    void actionTriggered();

private:
    QLabel* icon_ = nullptr;
    QLabel* text_ = nullptr;
    QPushButton* button_ = nullptr;
    QString iconName_;
};

}  // namespace eda::ui
