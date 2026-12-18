#include "ui/TextGroupsView.h"

#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

#include "data/transform/TextGroups.h"
#include "ui/Icons.h"
#include "ui/charts/SelectionModel.h"

namespace eda::ui {

TextGroupsView::TextGroupsView(int datasetId, const QString& textColumn, const workers::TextGroupSummary& s, SelectionModel* selection,
                               const QString& assistantLocked, QWidget* parent)
    : QWidget(parent), datasetId_(datasetId), textColumn_(textColumn), selection_(selection) {
    auto* lay = new QVBoxLayout(this);
    // QUESTIONS #69: say which outlier score was computed
    const QString score = s.outlierScore == "approximate"
                              ? tr(" Outlier score: approximate (from the map's neighbour graph, used from 4,096 distinct texts on; "
                                   "Settings > Exact outlier score for text groups).")
                          : s.outlierScore == "exact" ? tr(" Outlier score: exact.")
                                                      : QString();
    auto* intro = new QLabel(tr("%1 texts (%2 distinct) in %3 groups; %4 rows fit no group. Click a group to select its rows.")
                                     .arg(s.rows)
                                     .arg(s.distinctTexts)
                                     .arg(s.clusters.size())
                                     .arg(s.noiseRows) +
                                 score,
                             this);
    intro->setObjectName("textGroupsIntro");
    intro->setWordWrap(true);
    lay->addWidget(intro);
    table_ = new QTableWidget(int(s.clusters.size()) + 1, 5, this);
    table_->setObjectName("textGroupsTable");
    table_->setHorizontalHeaderLabels({tr("Group"), tr("Rows"), tr("Label"), tr("Keywords"), tr("Suggested name")});
    table_->verticalHeader()->hide();
    table_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    table_->horizontalHeader()->setSectionResizeMode(kNameColumn, QHeaderView::Stretch);
    table_->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);  // only the name is editable
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    const auto put = [this](int row, int group, qint64 rows, const QString& words) {
        auto* g = new QTableWidgetItem(group < 0 ? tr("no group") : QString::number(group));
        g->setData(Qt::UserRole, group);
        table_->setItem(row, 0, g);
        table_->setItem(row, 1, new QTableWidgetItem(QString::number(rows)));
        table_->setItem(row, 2, new QTableWidgetItem());
        table_->setItem(row, 3, new QTableWidgetItem(words));
        auto* name = new QTableWidgetItem();
        if (group < 0) name->setFlags(name->flags() & ~Qt::ItemIsEditable);
        table_->setItem(row, kNameColumn, name);
        for (int c = 0; c < kNameColumn; ++c) table_->item(row, c)->setFlags(table_->item(row, c)->flags() & ~Qt::ItemIsEditable);
    };
    int row = 0;
    for (const auto& c : s.clusters) {
        QStringList words;
        for (const auto& k : c.keywords) words << QString::fromStdString(k);
        put(row++, c.cluster, c.rows, words.join(QStringLiteral(", ")));
    }
    put(row, -1, s.noiseRows, tr("(texts unlike any group)"));
    table_->setColumnHidden(kNameColumn, !assistantLocked.isEmpty());  // without the Assistant it would stay empty
    lay->addWidget(table_);
    connect(table_, &QTableWidget::cellClicked, this, [this](int r, int) { selectGroup(r); });

    auto* buttons = new QHBoxLayout;
    labelBtn_ = new QPushButton(tr("Label group…"), this);
    labelBtn_->setObjectName("textGroupsLabel");
    labelBtn_->setEnabled(false);
    labelBtn_->setToolTip(tr("Click a group first"));
    suggestBtn_ = new QPushButton(tr("Suggest names"), this);
    suggestBtn_->setObjectName("textGroupsSuggest");
    if (assistantLocked.isEmpty()) {
        suggestBtn_->setToolTip(tr("The Assistant names each group from its keywords and 3 of its most common texts, on this PC. "
                                   "Double-click a name to change it."));
    } else {
        suggestBtn_->setEnabled(false);
        icons::set(suggestBtn_, QStringLiteral("lock"));
        suggestBtn_->setToolTip(tr("Locked: %1").arg(assistantLocked));
    }
    connect(suggestBtn_, &QPushButton::clicked, this, [this] {
        suggestBtn_->setEnabled(false);
        naming_->setText(tr("The Assistant is naming the groups…"));
        naming_->show();
        emit namesRequested(datasetId_);
    });
    auto* exportBtn = new QPushButton(tr("Export labels…"), this);
    exportBtn->setObjectName("textGroupsExport");
    exportBtn->setToolTip(tr("CSV (row_key, label_set, label, author, time) or Label Studio tasks (JSON, text only)"));
    buttons->addWidget(labelBtn_);
    buttons->addWidget(suggestBtn_);
    buttons->addWidget(exportBtn);
    buttons->addStretch();
    lay->addLayout(buttons);
    naming_ = new QLabel(this);
    naming_->setObjectName("muted");
    naming_->setWordWrap(true);
    naming_->hide();
    lay->addWidget(naming_);
    connect(table_, &QTableWidget::itemSelectionChanged, this, [this] {
        const bool any = !table_->selectedItems().isEmpty();
        labelBtn_->setEnabled(any);
        labelBtn_->setToolTip(any ? tr("Give every text in this group a label (an empty label clears it)") : tr("Click a group first"));
    });
    connect(labelBtn_, &QPushButton::clicked, this, [this] {
        const int r = table_->currentRow();
        if (r < 0) return;
        bool ok = false;
        const QString given = table_->item(r, 2)->text();
        const QString label = QInputDialog::getText(this, tr("Label group"), tr("Label for every text in this group:"), QLineEdit::Normal,
                                                    given.isEmpty() ? table_->item(r, kNameColumn)->text() : given, &ok);
        if (ok) requestLabel(r, label.trimmed());
    });
    connect(exportBtn, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getSaveFileName(this, tr("Export labels"), tr("labels.csv"),
                                                          tr("CSV file (*.csv);;Label Studio tasks (*.json)"));
        if (!path.isEmpty()) emit exportRequested(datasetId_, path);
    });
}

void TextGroupsView::selectGroup(int row) {
    const QTableWidgetItem* it = table_->item(row, 0);
    if (!it) return;
    const double k = it->data(Qt::UserRole).toInt();
    selection_->setRanges(datasetId_, {data::charts::Range{data::transform::kTextGroupColumn, false, k, k}});
}

void TextGroupsView::requestLabel(int row, const QString& label) {
    if (const QTableWidgetItem* it = table_->item(row, 0)) emit labelRequested(datasetId_, it->data(Qt::UserRole).toInt(), label);
}

void TextGroupsView::setSuggestedName(int group, const QString& name, const QStringList& terms) {
    for (int r = 0; r < table_->rowCount(); ++r) {
        if (table_->item(r, 0)->data(Qt::UserRole).toInt() != group) continue;
        QTableWidgetItem* it = table_->item(r, kNameColumn);
        it->setText(name);
        it->setToolTip(name.isEmpty() ? tr("The Assistant could not name this group from its keywords")
                                      : tr("Suggested by the Assistant from: %1 and 3 example texts. Double-click to change it.").arg(terms.join(QStringLiteral(", "))));
    }
}

void TextGroupsView::namingFinished(const QString& message) {
    suggestBtn_->setEnabled(true);
    naming_->setText(message);
    naming_->setVisible(!message.isEmpty());
}

QString TextGroupsView::suggestedName(int group) const {
    for (int r = 0; r < table_->rowCount(); ++r)
        if (table_->item(r, 0)->data(Qt::UserRole).toInt() == group) return table_->item(r, kNameColumn)->text();
    return {};
}

void TextGroupsView::setGroupLabel(int group, const QString& label) {
    for (int r = 0; r < table_->rowCount(); ++r) {
        if (table_->item(r, 0)->data(Qt::UserRole).toInt() == group) table_->item(r, 2)->setText(label);
    }
    table_->resizeColumnToContents(2);
}

}  // namespace eda::ui
