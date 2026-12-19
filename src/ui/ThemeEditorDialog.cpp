#include "ui/ThemeEditorDialog.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPixmap>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QVBoxLayout>

#include "ui/SaveFile.h"
#include "ui/Theme.h"
#include "ui/theme/PlotStyle.h"

namespace eda::ui {

namespace {

void select(QComboBox* box, int value) {
    const QSignalBlocker block(box);
    box->setCurrentIndex(std::max(0, box->findData(value)));
}

QString ratio(double r) { return QLocale().toString(r, 'f', 1) + QStringLiteral(":1"); }

// The token names of theme::textPairs in words.
QString words(const char* token) {
    static const std::pair<const char*, const char*> names[] = {
        {"text", "text"}, {"muted", "secondary text"}, {"primary", "accent"}, {"accentText", "links"}, {"successText", "green text"},
        {"warningText", "warning text"}, {"dangerText", "error text"}, {"onPrimary", "text on buttons"}, {"onAccent", "text on highlights"},
        {"bg", "page"}, {"surface", "panels"}, {"elevated", "cards"}, {"selection", "selected rows"}, {"primaryTint", "tinted chips"},
        {"primaryHover", "buttons under the mouse"}, {"accentFill", "highlights"}};
    for (const auto& [k, v] : names)
        if (qstrcmp(token, k) == 0) return QString::fromLatin1(v);
    return QString::fromLatin1(token);
}

}  // namespace

ThemeEditorDialog::ThemeEditorDialog(const theme::Appearance& appearance, QWidget* parent) : QDialog(parent), base_(appearance) {
    setObjectName("themeEditor");
    setWindowTitle(tr("Customize theme"));
    auto* layout = new QVBoxLayout(this);
    layout->setSpacing(theme::space::m);
    auto* intro = new QLabel(tr("Changes show at once in the whole app. Save keeps them for you on this PC; Export writes a .edatheme file "
                                "to share."),
                             this);
    intro->setObjectName("muted");
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto* body = new QHBoxLayout;
    body->setSpacing(theme::space::l);
    layout->addLayout(body, 1);
    auto* form = new QFormLayout;
    form->setSpacing(theme::space::s);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    body->addLayout(form, 3);
    const auto combo = [&](const QString& label, const char* name) {
        auto* box = new QComboBox(this);
        box->setObjectName(QString::fromLatin1(name));
        form->addRow(label, box);
        return box;
    };
    workspace_ = combo(tr("Base"), "theme.base");
    workspace_->addItem(tr("Light"), 0);
    workspace_->addItem(tr("Dark"), 1);
    const auto colorButton = [&](const QString& label, const char* name, const QString& tip) {
        auto* b = new QPushButton(this);
        b->setObjectName(QString::fromLatin1(name));
        b->setToolTip(tip);
        form->addRow(label, b);
        return b;
    };
    accentBtn_ = colorButton(tr("Accent"), "theme.accent", tr("Primary buttons, checked items and the active tab"));
    secondBtn_ = colorButton(tr("Second colour"), "theme.second", tr("Selection, focus rings, links and chart highlights"));
    connect(accentBtn_, &QPushButton::clicked, this, [this] {
        const QColor c = QColorDialog::getColor(accent_.isValid() ? accent_ : theme::colors(base_.workspaceDark).primary, this, tr("Accent"));
        if (c.isValid()) setAccent(c);
    });
    connect(secondBtn_, &QPushButton::clicked, this, [this] {
        const QColor c = QColorDialog::getColor(second_.isValid() ? second_ : theme::colors(base_.workspaceDark).accentFill, this, tr("Second colour"));
        if (c.isValid()) setSecond(c);
    });
    backdrop_ = combo(tr("Background"), "theme.backdrop");
    backdrop_->addItem(tr("Solid"), int(theme::Backdrop::Solid));
    backdrop_->addItem(tr("Gradient"), int(theme::Backdrop::Gradient));
    backdrop_->addItem(tr("Glass"), int(theme::Backdrop::Glass));
    backdrop_->setItemData(2,
                           glassAvailable() ? tr("The Windows material behind the pages; it shows from the next start of the app")
                                            : tr("This version of Windows has no glass material: the gradient is drawn instead"),
                           Qt::ToolTipRole);
    auto* opacityRow = new QHBoxLayout;
    opacity_ = new QSlider(Qt::Horizontal, this);
    opacity_->setObjectName("theme.opacity");
    opacity_->setRange(theme::kMinCardOpacity, 100);
    opacity_->setAccessibleName(tr("Card opacity"));
    opacity_->setToolTip(tr("How much of the background shows through the cards (Gradient and Glass)"));
    opacityText_ = new QLabel(this);
    opacityText_->setMinimumWidth(QFontMetrics(font()).horizontalAdvance(QStringLiteral("100 %")) + theme::space::s);
    opacityRow->addWidget(opacity_, 1);
    opacityRow->addWidget(opacityText_);
    form->addRow(tr("Card opacity"), opacityRow);
    radius_ = new QSpinBox(this);
    radius_->setObjectName("theme.radius");
    radius_->setRange(theme::kMinCardRadius, theme::kMaxCardRadius);
    radius_->setSuffix(tr(" px"));
    form->addRow(tr("Card corners"), radius_);
    font_ = combo(tr("Font"), "theme.font");
    for (theme::UiFont f : theme::allUiFonts()) {
        const QString family = theme::familyOf(f);
        font_->addItem(family, int(f));
        if (!QFontDatabase::hasFamily(family)) {
            auto* item = qobject_cast<QStandardItemModel*>(font_->model())->item(font_->count() - 1);
            item->setEnabled(false);
            item->setToolTip(tr("This font is not installed on this PC."));
        }
    }
    size_ = combo(tr("Font size"), "theme.size");
    for (int pt = theme::kMinPt; pt <= theme::kMaxPt; ++pt) size_->addItem(tr("%1 pt").arg(pt), pt);
    chart_ = combo(tr("Chart theme"), "theme.chart");
    chart_->addItem(tr("Keep my chart style"), -1);
    for (plotstyle::Preset p : plotstyle::allPresets()) chart_->addItem(plotstyle::presetName(p), int(p));

    // The preview: a card as the pages draw it (it follows every change, as the whole app does).
    auto* preview = new QFrame(this);
    preview->setObjectName("card");
    auto* pv = new QVBoxLayout(preview);
    pv->setContentsMargins(theme::space::m, theme::space::m, theme::space::m, theme::space::m);
    auto* title = new QLabel(tr("Preview"), preview);
    title->setObjectName("cardTitle");
    auto* text = new QLabel(tr("Body text on a card."), preview);
    auto* muted = new QLabel(tr("Secondary text and notes."), preview);
    muted->setObjectName("muted");
    auto* link = new QLabel(tr("Links and selections"), preview);
    link->setProperty("severity", "info");
    auto* warn = new QLabel(tr("A warning"), preview);
    warn->setProperty("severity", "warning");
    auto* primary = new QCheckBox(tr("A checked item in the accent colour"), preview);
    primary->setChecked(true);
    primary->setFocusPolicy(Qt::NoFocus);
    for (QWidget* w : {static_cast<QWidget*>(title), static_cast<QWidget*>(text), static_cast<QWidget*>(muted), static_cast<QWidget*>(link),
                       static_cast<QWidget*>(warn), static_cast<QWidget*>(primary)})
        pv->addWidget(w);
    pv->addStretch();
    body->addWidget(preview, 2);

    contrast_ = new QLabel(this);
    contrast_->setObjectName("theme.contrast");
    contrast_->setWordWrap(true);
    contrast_->setTextFormat(Qt::PlainText);
    layout->addWidget(contrast_);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    save_ = buttons->button(QDialogButtonBox::Save);
    save_->setObjectName("theme.save");
    auto* import = buttons->addButton(tr("Import…"), QDialogButtonBox::ActionRole);
    import->setObjectName("theme.import");
    auto* exportBtn = buttons->addButton(tr("Export…"), QDialogButtonBox::ActionRole);
    exportBtn->setObjectName("theme.export");
    auto* reset = buttons->addButton(tr("Use the defaults"), QDialogButtonBox::ResetRole);
    reset->setObjectName("theme.reset");
    connect(import, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, tr("Import a theme"), {}, tr("Themes (*.edatheme)"));
        if (!path.isEmpty()) importFile(path);
    });
    connect(exportBtn, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getSaveFileName(this, tr("Export the theme"), tr("My theme.edatheme"), tr("Themes (*.edatheme)"));
        if (!path.isEmpty()) exportFile(path);
    });
    connect(reset, &QPushButton::clicked, this, [this] {
        theme::Appearance a = base_;
        a.look = theme::ThemeLook{};
        a.font = theme::Appearance{}.font;
        a.basePt = theme::Appearance{}.basePt;
        fill(a);
        edited();
    });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    fill(appearance);
    for (QComboBox* box : {workspace_, backdrop_, font_, size_, chart_}) connect(box, &QComboBox::currentIndexChanged, this, &ThemeEditorDialog::edited);
    connect(opacity_, &QSlider::valueChanged, this, &ThemeEditorDialog::edited);
    connect(radius_, &QSpinBox::valueChanged, this, &ThemeEditorDialog::edited);
}

void ThemeEditorDialog::showColor(QPushButton* button, const QColor& c, const QString& fallback) {
    const QColor shown = c.isValid() ? c : (button == accentBtn_ ? theme::colorsFor(appearance()).primary : theme::colorsFor(appearance()).accentFill);
    QPixmap swatch(14, 14);
    swatch.fill(shown);
    button->setIcon(QIcon(swatch));
    button->setText(c.isValid() ? c.name().toUpper() : fallback);
}

void ThemeEditorDialog::fill(const theme::Appearance& a) {
    accent_ = a.look.accent;
    second_ = a.look.second;
    select(workspace_, a.workspaceDark ? 1 : 0);
    select(backdrop_, int(a.look.backdrop));
    select(font_, int(a.font));
    select(size_, a.basePt);
    select(chart_, a.look.chartPreset);
    {
        const QSignalBlocker b1(opacity_), b2(radius_);
        opacity_->setValue(a.look.cardOpacity);
        radius_->setValue(a.look.cardRadius);
    }
    showColor(accentBtn_, accent_, tr("Built-in violet"));
    showColor(secondBtn_, second_, tr("Built-in sky"));
    check();
}

theme::Appearance ThemeEditorDialog::appearance() const {
    theme::Appearance a = base_;
    a.workspaceDark = workspace_->currentData().toInt() == 1;
    a.font = theme::UiFont(font_->currentData().toInt());
    a.basePt = size_->currentData().toInt();
    a.look.accent = accent_;
    a.look.second = second_;
    a.look.backdrop = theme::Backdrop(backdrop_->currentData().toInt());
    a.look.cardOpacity = opacity_->value();
    a.look.cardRadius = radius_->value();
    a.look.chartPreset = chart_->currentData().toInt();
    return a;
}

void ThemeEditorDialog::setAccent(const QColor& c) {
    accent_ = c;
    showColor(accentBtn_, accent_, tr("Built-in violet"));
    edited();
}

void ThemeEditorDialog::setSecond(const QColor& c) {
    second_ = c;
    showColor(secondBtn_, second_, tr("Built-in sky"));
    edited();
}

double ThemeEditorDialog::worstContrast() const {
    const theme::TextPair w = theme::worstPair(appearance());
    return theme::contrastRatio(w.fgColor, w.bgColor);
}

QString ThemeEditorDialog::contrastText() const { return contrast_->text(); }

void ThemeEditorDialog::check() {
    const theme::Appearance a = appearance();
    const theme::TextPair w = theme::worstPair(a);
    const double r = theme::contrastRatio(w.fgColor, w.bgColor);
    const bool ok = r >= 4.5;
    opacityText_->setText(tr("%1 %").arg(a.look.cardOpacity));
    const bool cardsSolid = a.look.backdrop == theme::Backdrop::Solid;
    opacity_->setEnabled(!cardsSolid);
    QString where = tr("%1 on %2").arg(words(w.fg), words(w.bg));
    if (a.look.backdrop == theme::Backdrop::Glass) where += tr("; glass is checked with black and with white behind it");
    contrast_->setText(ok ? tr("Lowest text contrast: %1 (%2). Every text passes 4.5:1.").arg(ratio(r), where)
                          : tr("Lowest text contrast: %1 (%2), below 4.5:1. Choose another accent or second colour, or more card opacity; "
                               "Save is off until every text passes.")
                                .arg(ratio(r), where));
    contrast_->setProperty("severity", ok ? "success" : "danger");
    contrast_->style()->unpolish(contrast_);
    contrast_->style()->polish(contrast_);
    save_->setEnabled(ok);
}

void ThemeEditorDialog::edited() {
    check();
    emit changed(appearance());
}

bool ThemeEditorDialog::importFile(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        contrast_->setText(tr("Could not read %1.").arg(path));
        return false;
    }
    QString error;
    const auto a = theme::fromThemeFile(f.read(64 * 1024 + 1), appearance(), &error, &name_);
    if (!a) {
        contrast_->setText(tr("Not imported: %1.").arg(error));
        contrast_->setProperty("severity", "danger");
        contrast_->style()->polish(contrast_);
        return false;
    }
    fill(*a);
    edited();
    return true;
}

bool ThemeEditorDialog::exportFile(const QString& path) {
    const Status st = saveFile(path, theme::toThemeFile(appearance(), name_.isEmpty() ? tr("My theme") : name_));
    if (!st.isOk()) {
        contrast_->setText(tr("Could not save %1: %2").arg(path, QString::fromStdString(st.message())));
        return false;
    }
    return true;
}

}  // namespace eda::ui
