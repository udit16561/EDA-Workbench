#pragma once

// Empty state (v0.1.1, DESIGN_SYSTEM.md): one muted icon, one line, at most one action, centred.
// Used instead of large empty boxes. The action is the page's primary button when the page has no
// other content (one primary button per view).

#include <QString>
#include <QWidget>

class QLabel;
class QPushButton;

namespace eda::ui {

// v1.4 S6: where an empty state's "See it with a sample" link goes (the window connects once and opens
// the Start tile of that id with its sample).
class EmptyStateTiles : public QObject {
    Q_OBJECT
signals:
    void requested(const QString& tileId);
};

class EmptyState : public QWidget {
    Q_OBJECT
public:
    EmptyState(const QString& icon, const QString& text, QWidget* parent = nullptr);
    void setText(const QString& text);
    QString text() const;
    // Shows a button that runs `slot`; an empty label hides the button.
    void setAction(const QString& label, bool primary = true);
    QPushButton* button() const { return button_; }
    // v1.4 S6: a quiet link under the text to a Start tile (StartPage::featureTiles id); empty id hides it.
    void setTile(const QString& tileId, const QString& label = {});
    QString tile() const { return tile_; }
    QPushButton* tileLink() const { return tileLink_; }
    static EmptyStateTiles& tiles();

signals:
    void actionTriggered();

private:
    QLabel* icon_ = nullptr;
    QLabel* text_ = nullptr;
    QPushButton* button_ = nullptr;
    QPushButton* tileLink_ = nullptr;
    QString iconName_, tile_;
};

}  // namespace eda::ui
