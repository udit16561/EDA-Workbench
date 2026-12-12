#pragma once

// Command palette (Ctrl+Shift+P since v1.1; Ctrl+K before, UPGRADE_PLAN §4.2): every action of the window, searchable, with its
// menu path and shortcut. Actions are collected when the palette opens, from the menu bar
// (submenus included) and from every toolbar (tool-button menus included), so a new action shows
// up without being registered anywhere.

#include <QDialog>
#include <QList>
#include <QPointer>
#include <QString>

class QAction;
class QLineEdit;
class QMainWindow;
class QTreeWidget;

namespace eda::ui {

class CommandPalette : public QDialog {
    Q_OBJECT
public:
    struct Command {
        QPointer<QAction> action;
        QString path;  // "File › Import file as table…"
    };

    explicit CommandPalette(QMainWindow* window);

    // All commands of `window` (separators, empty and excluded actions skipped, no duplicates).
    static QList<Command> collect(QMainWindow* window);
    // Actions with this object name are not listed (the palette's own action).
    static constexpr const char* kExcludeName = "action.commandPalette";

    void showPalette();  // re-collects, clears the filter, shows and focuses the search field
    void setFilter(const QString& text);
    QStringList visiblePaths() const;
    // Runs the selected command (if it is enabled) after the palette closes. False if none.
    bool triggerCurrent();
    QLineEdit* searchField() const { return search_; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void rebuild();
    QMainWindow* window_ = nullptr;
    QLineEdit* search_ = nullptr;
    QTreeWidget* list_ = nullptr;
    QList<Command> commands_;
};

}  // namespace eda::ui
