#pragma once
// Settings > Appearance: every change shows at once in the whole app (changed); Cancel brings the
// appearance from before back, OK keeps it. The main window applies and saves it.

#include <QDialog>

#include "ui/theme/Tokens.h"

class QComboBox;

namespace eda::ui {

class AppearanceDialog : public QDialog {
    Q_OBJECT
public:
    explicit AppearanceDialog(const theme::Appearance& appearance, QWidget* parent = nullptr);
    theme::Appearance appearance() const;

signals:
    void changed(const eda::ui::theme::Appearance& appearance);

private:
    void fill(const theme::Appearance& appearance);  // the fields, without changed()
    void edited();

    QComboBox *frame_, *workspace_, *font_, *size_, *numbers_, *density_, *motion_;
};

}  // namespace eda::ui
