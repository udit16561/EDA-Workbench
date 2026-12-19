#include "ui/AppearanceDialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStandardItemModel>
#include <QVBoxLayout>

#include "ui/ThemeEditorDialog.h"

namespace eda::ui {

namespace {

void select(QComboBox* box, int value) {
    const QSignalBlocker block(box);
    box->setCurrentIndex(std::max(0, box->findData(value)));
}

enum Style { kStandard, kGlassLight, kGlassDark, kCustom };

int styleOf(const theme::Appearance& a) {
    if (a.look == theme::ThemeLook{}) return kStandard;
    for (const bool dark : {false, true})
        if (const auto g = theme::glassPreset(a, dark); g.look == a.look && g.frame == a.frame && g.workspaceDark == a.workspaceDark)
            return dark ? kGlassDark : kGlassLight;
    return kCustom;
}

}  // namespace

AppearanceDialog::AppearanceDialog(const theme::Appearance& appearance, QWidget* parent) : QDialog(parent) {
    setObjectName("appearanceDialog");
    setWindowTitle(tr("Appearance"));
    auto* layout = new QVBoxLayout(this);
    layout->setSpacing(theme::space::m);
    auto* intro = new QLabel(tr("Changes show at once. They are saved for you on this PC, not in the project."), this);
    intro->setObjectName("muted");
    intro->setWordWrap(true);
    layout->addWidget(intro);
    auto* form = new QFormLayout;
    form->setSpacing(theme::space::s);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    layout->addLayout(form);
    const auto add = [&](const QString& label, const char* name) {
        auto* box = new QComboBox(this);
        box->setObjectName(QString::fromLatin1(name));
        auto* text = new QLabel(label, this);
        text->setBuddy(box);
        form->addRow(text, box);
        return box;
    };
    style_ = add(tr("S&tyle:"), "appearance.style");
    style_->addItem(tr("Standard"), kStandard);
    style_->addItem(tr("Glass Light"), kGlassLight);
    style_->addItem(tr("Glass Dark"), kGlassDark);
    style_->addItem(tr("My theme"), kCustom);
    style_->setToolTip(tr("Glass: translucent cards over the Windows glass material (Windows 11; a gradient on Windows 10)"));
    customize_ = new QPushButton(tr("Customize theme…"), this);
    customize_->setObjectName("appearance.customize");
    customize_->setToolTip(tr("Accent and second colour, background, cards, font and the chart theme; import and export .edatheme files"));
    form->addRow(QString(), customize_);
    connect(customize_, &QPushButton::clicked, this, &AppearanceDialog::customizeTheme);
    frame_ = add(tr("&Frame (header, rail, panel titles):"), "appearance.frame");
    frame_->addItem(tr("Violet Sky"), int(theme::FrameTheme::VioletSky));
    frame_->addItem(tr("Light"), int(theme::FrameTheme::Light));
    frame_->addItem(tr("Dark"), int(theme::FrameTheme::Dark));
    workspace_ = add(tr("&Workspace (pages, charts, tables):"), "appearance.workspace");
    workspace_->addItem(tr("Light"), 0);
    workspace_->addItem(tr("Dark"), 1);
    font_ = add(tr("Font &of the app:"), "appearance.font");
    for (theme::UiFont f : theme::allUiFonts()) {
        const QString family = theme::familyOf(f);
        font_->addItem(f == theme::UiFont::SegoeUi ? tr("%1 (Windows)").arg(family) : family, int(f));
        if (!QFontDatabase::hasFamily(family)) {
            auto* item = qobject_cast<QStandardItemModel*>(font_->model())->item(font_->count() - 1);
            item->setEnabled(false);
            item->setToolTip(tr("This font is not installed on this PC."));
        }
    }
    size_ = add(tr("Font &size:"), "appearance.size");
    for (int pt = theme::kMinPt; pt <= theme::kMaxPt; ++pt) size_->addItem(tr("%1 pt").arg(pt), pt);
    numbers_ = add(tr("Font of &numbers in tables:"), "appearance.numbers");
    numbers_->addItem(QString::fromLatin1(theme::font::mono), 1);
    numbers_->addItem(tr("Same as the app"), 0);
    density_ = add(tr("Space between i&tems:"), "appearance.density");
    density_->addItem(tr("Comfortable"), int(theme::Density::Comfortable));
    density_->addItem(tr("Compact"), int(theme::Density::Compact));
    motion_ = add(tr("&Motion:"), "appearance.motion");
    motion_->addItem(tr("Full (charts grow in, cards fade in)"), 0);
    motion_->addItem(tr("Reduced (no animation)"), 1);
    motion_->setToolTip(tr("Animations are also off when Windows \"Show animations\" is off"));

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    auto* reset = buttons->addButton(tr("Use the defaults"), QDialogButtonBox::ResetRole);
    reset->setObjectName("appearance.reset");
    connect(reset, &QPushButton::clicked, this, [this] {
        fill(theme::Appearance{});
        edited();
    });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    fill(appearance);
    // Only now: adding the first item of a list already changes its index.
    for (QComboBox* box : {frame_, workspace_, font_, size_, numbers_, density_, motion_})
        connect(box, &QComboBox::currentIndexChanged, this, &AppearanceDialog::edited);
    connect(style_, &QComboBox::currentIndexChanged, this, &AppearanceDialog::styleChosen);
}

void AppearanceDialog::styleChosen() {
    const int s = style_->currentData().toInt();
    if (s == kCustom) return customizeTheme();
    theme::Appearance a = appearance();
    if (s == kStandard) a.look = theme::ThemeLook{};
    else a = theme::glassPreset(a, s == kGlassDark);
    fill(a);
    edited();
}

void AppearanceDialog::customizeTheme() {
    const theme::Appearance before = appearance();
    ThemeEditorDialog editor(before, this);
    connect(&editor, &ThemeEditorDialog::changed, this, [this](const theme::Appearance& a) { emit changed(a); });
    if (editor.exec() == QDialog::Accepted) fill(editor.appearance());
    else fill(before);
    edited();
}

void AppearanceDialog::fill(const theme::Appearance& a) {
    look_ = a.look;
    select(style_, styleOf(a));
    select(frame_, int(a.frame));
    select(workspace_, a.workspaceDark);
    select(font_, int(a.font));
    select(size_, a.basePt);
    select(numbers_, a.monoNumbers);
    select(density_, int(a.density));
    select(motion_, a.reduceMotion ? 1 : 0);
}

theme::Appearance AppearanceDialog::appearance() const {
    theme::Appearance a;
    a.frame = theme::FrameTheme(frame_->currentData().toInt());
    a.workspaceDark = workspace_->currentData().toInt() == 1;
    a.font = theme::UiFont(font_->currentData().toInt());
    a.basePt = size_->currentData().toInt();
    a.monoNumbers = numbers_->currentData().toInt() == 1;
    a.density = theme::Density(density_->currentData().toInt());
    a.reduceMotion = motion_->currentData().toInt() == 1;
    a.look = look_;
    return a;
}

void AppearanceDialog::edited() { emit changed(appearance()); }

}  // namespace eda::ui
