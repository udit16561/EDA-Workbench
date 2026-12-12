#pragma once

#include <QDialog>

#include "data/samples/Samples.h"

class QCheckBox;
class QComboBox;
class QLineEdit;
class QSpinBox;

namespace eda::ui {

class SyntheticDataDialog : public QDialog {
    Q_OBJECT
public:
    explicit SyntheticDataDialog(const QString& defaultDir, QWidget* parent = nullptr);

    data::samples::SensorSpec spec() const;
    QString outputDir() const;
    QString baseName() const;
    bool importAfter() const;

private:
    QComboBox* rows_ = nullptr;
    QSpinBox* groups_ = nullptr;
    QSpinBox* seed_ = nullptr;
    QLineEdit* dir_ = nullptr;
    QCheckBox* import_ = nullptr;
};

}  // namespace eda::ui
