#pragma once

// Start page (v0.1.1 sketch agreed with the owner): hero title and subtitle, three action cards
// (Import data = the page's one primary button, Try sample dataset, Open project) and the recent
// projects as cards (name, dataset count, last opened; right-click "Remove from list").
// Every button runs a window QAction, so it does the same as the menu and the command palette.
// v1.4 S6: below the cards, ten feature tiles ("See what it can do"); each opens its feature with a
// built-in sample loaded (the window does the opening, see MainWindow::openFeatureTile).

#include <QList>
#include <QString>
#include <QWidget>

#include <cstdint>

class QAction;
class QFrame;
class QGridLayout;
class QLabel;
class QPushButton;
class QRadioButton;

namespace eda::ui {

class EmptyState;

class StartPage : public QWidget {
    Q_OBJECT
public:
    struct Actions {
        QAction* importCopy = nullptr;    // Copy into project
        QAction* importLink = nullptr;    // Read original file (no copy)
        QAction* sample = nullptr;        // Try sample dataset
        QAction* openProject = nullptr;
        QAction* newProject = nullptr;
    };
    struct RecentEntry {
        QString path;
        bool exists = false;
        QString openedAt;  // ISO-8601 UTC, may be empty
    };

    struct FeatureTile {
        QString id, icon, title, text, sample;  // sample: the sample's name as the menu shows it
    };
    static QList<FeatureTile> featureTiles();  // in the order the page shows them

    StartPage(const Actions& actions, QWidget* parent = nullptr);
    QWidget* tilesArea() const { return tilesArea_; }
    QPushButton* featureTileButton(const QString& id) const;

    // Newest first. Folders that no longer exist are shown disabled ("Not found"). Dataset counts
    // are read in the background and filled in when ready.
    void setRecentProjects(const QList<RecentEntry>& entries);
    int recentCount() const { return int(cards_.size()); }
    QFrame* recentCard(int index) const;
    QString recentName(int index) const;
    QString recentDetail(int index) const;
    bool recentEnabled(int index) const;
    void activateRecent(int index);
    bool importCopiesFiles() const;  // the selected import option

    static QString relativeDay(const QString& isoUtc);  // "today", "yesterday", "3 days ago", "12 Oct 2026"

signals:
    void recentProjectActivated(const QString& path);
    void removeRecentRequested(const QString& path);
    void featureRequested(const QString& id);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    struct Card {
        QFrame* frame = nullptr;
        QLabel* name = nullptr;
        QLabel* detail = nullptr;
        QString path;
        QString opened;
        bool enabled = false;
    };
    QFrame* actionCard(const QString& icon, const QString& title, const QString& text);
    void setDatasetCount(std::uint64_t generation, const QString& path, int datasets);

    Actions actions_;
    QRadioButton* copy_ = nullptr;
    QRadioButton* link_ = nullptr;
    QGridLayout* grid_ = nullptr;
    QWidget* tilesArea_ = nullptr;
    EmptyState* noRecent_ = nullptr;
    QList<Card> cards_;
    std::uint64_t generation_ = 0;
};

}  // namespace eda::ui
