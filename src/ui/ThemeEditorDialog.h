#pragma once
// v1.4 S4: Settings > Appearance > Customize theme…: the accent and second colour, what is behind the pages
// (solid, gradient or glass), the cards' opacity and corner radius, the font and its size, and the chart
// theme that goes with it. Every change shows at once in the whole app (changed); a live check finds the
// lowest text contrast on every surface (glass: with black and with white behind it) and turns Save off
// below 4.5:1. Import and Export read and write .edatheme files (strict JSON, theme/Tokens.h).

#include <QDialog>

#include "ui/theme/Tokens.h"

class QComboBox;
class QLabel;
class QPushButton;
class QSlider;
class QSpinBox;

namespace eda::ui {

class ThemeEditorDialog : public QDialog {
    Q_OBJECT
public:
    explicit ThemeEditorDialog(const theme::Appearance& appearance, QWidget* parent = nullptr);
    theme::Appearance appearance() const;
    double worstContrast() const;
    QString contrastText() const;
    QPushButton* saveButton() const { return save_; }
    // The theme's colours (the Accent and Second colour buttons open a colour picker for these).
    void setAccent(const QColor& c);
    void setSecond(const QColor& c);
    // Import… and Export… without their file dialogs: false and contrastText() says why.
    bool importFile(const QString& path);
    bool exportFile(const QString& path);

signals:
    void changed(const eda::ui::theme::Appearance& appearance);

private:
    void fill(const theme::Appearance& a);  // the fields, without changed()
    void edited();
    void showColor(QPushButton* button, const QColor& c, const QString& fallback);
    void check();

    theme::Appearance base_;  // what the fields do not cover (frame, density, motion…)
    QColor accent_, second_;
    QComboBox *workspace_, *backdrop_, *font_, *size_, *chart_;
    QPushButton *accentBtn_, *secondBtn_, *save_;
    QSlider* opacity_;
    QLabel* opacityText_;
    QSpinBox* radius_;
    QLabel* contrast_;
    QString name_;
};

}  // namespace eda::ui
