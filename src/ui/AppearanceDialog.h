#pragma once
// Settings > Appearance: every change shows at once in the whole app (changed); Cancel brings the
// appearance from before back, OK keeps it. The main window applies and saves it.
// v1.4 S4: Style picks Standard, Glass Light, Glass Dark or the user's own theme (Customize theme…).

#include <QDialog>

#include "ui/theme/Tokens.h"

class QComboBox;
class QPushButton;

namespace eda::ui {

class AppearanceDialog : public QDialog {
    Q_OBJECT
public:
    explicit AppearanceDialog(const theme::Appearance& appearance, QWidget* parent = nullptr);
    theme::Appearance appearance() const;
    QComboBox* styleBox() const { return style_; }
    QPushButton* customizeButton() const { return customize_; }

signals:
    void changed(const eda::ui::theme::Appearance& appearance);

private:
    void fill(const theme::Appearance& appearance);  // the fields, without changed()
    void edited();

    void styleChosen();
    void customizeTheme();

    QComboBox *style_, *frame_, *workspace_, *font_, *size_, *numbers_, *density_, *motion_;
    QPushButton* customize_ = nullptr;
    theme::ThemeLook look_;  // set by Style and Customize theme…
};

}  // namespace eda::ui
