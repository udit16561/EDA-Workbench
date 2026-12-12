#pragma once
// v1.2c: Data > Review labels… (the label.rows recipe step, data/transform/LabelRules.h). Shows the
// most uncertain rows of a dataset labelled with rules one by one, with the reason, the votes and the
// values. The decisions are saved together as one step; leaving without saving asks for a second click.

#include <QDialog>
#include <QLabel>

#include <map>
#include <vector>

#include "data/catalog/DatasetCatalog.h"
#include "data/transform/LabelRules.h"
#include "ui/Services.h"

class QComboBox;
class QPushButton;
class QTableWidget;

namespace eda::ui {

class ReviewDialog : public QDialog {
    Q_OBJECT
public:
    static constexpr int kQueueRows = 200;

    ReviewDialog(Services services, const data::DatasetInfo& base, QWidget* parent = nullptr);

    const data::DatasetInfo& base() const { return base_; }
    std::vector<data::transform::ReviewDecision> decisions() const;
    bool ready() const { return ready_; }
    const data::transform::ReviewQueue& queue() const { return queue_; }
    int position() const { return pos_; }
    QString status() const { return status_->text(); }
    QString reason() const { return reason_->text(); }
    QPushButton* saveButton() const { return save_; }

    void reject() override;

private:
    void load();
    void showRow(int position);
    void decide();
    void updateButtons();

    Services services_;
    data::DatasetInfo base_;
    data::transform::ReviewQueue queue_;
    std::map<int, QString> decided_;  // position in the queue -> label
    int pos_ = 0;
    bool ready_ = false;
    bool warned_ = false;
    QLabel* status_ = nullptr;
    QLabel* reason_ = nullptr;
    QTableWidget* values_ = nullptr;
    QComboBox* label_ = nullptr;
    QPushButton* back_ = nullptr;
    QPushButton* skip_ = nullptr;
    QPushButton* confirm_ = nullptr;
    QLabel* problem_ = nullptr;
    QPushButton* save_ = nullptr;
};

}  // namespace eda::ui
