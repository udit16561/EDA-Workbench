#include "ui/Icons.h"
#include "ui/Theme.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QPainter>
#include <QPalette>
#include <QPixmap>
#include <QSvgRenderer>

static void initIconResources() { Q_INIT_RESOURCE(icons); }

namespace eda::ui::icons {

namespace {
QHash<QString, QIcon>& cache() {
    static QHash<QString, QIcon> c;
    return c;
}

void ensureResources() {
    static const bool once = [] {
        initIconResources();
        return true;
    }();
    (void)once;
}
}  // namespace

QIcon get(const QString& name, const QColor& requested) {
    ensureResources();
    const QColor color = requested.isValid() ? requested : QApplication::palette().color(QPalette::WindowText);
    const QString key = name + QLatin1Char('|') + color.name();
    if (auto it = cache().constFind(key); it != cache().constEnd()) return *it;

    QFile f(QStringLiteral(":/icons/%1.svg").arg(name));
    if (!f.open(QIODevice::ReadOnly)) return {};
    QByteArray svg = f.readAll();
    svg.replace("currentColor", color.name().toLatin1());
    QSvgRenderer renderer(svg);
    if (!renderer.isValid()) return {};
    QIcon icon;
    for (int size : {16, 20, 24, 32, 48, 64}) {
        QPixmap pm(size, size);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        renderer.render(&p);
        p.end();
        icon.addPixmap(pm);
    }
    cache().insert(key, icon);
    return icon;
}

QStringList available() {
    ensureResources();
    QStringList out;
    for (const QString& f : QDir(QStringLiteral(":/icons")).entryList({QStringLiteral("*.svg")}, QDir::Files))
        out << f.chopped(4);
    return out;
}

namespace {
void applyOne(QObject* o) {
    const QString name = o->property(kProperty).toString();
    if (name.isEmpty()) return;
    if (auto* a = qobject_cast<QAction*>(o)) a->setIcon(get(name));
    else if (auto* b = qobject_cast<QAbstractButton*>(o))
        b->setIcon(get(name, b->property(kFrameProperty).toBool() ? theme::frameColors(currentAppearance().frame).muted : QColor()));
}
}  // namespace

void set(QObject* object, const QString& name) {
    if (!object) return;
    object->setProperty(kProperty, name);
    applyOne(object);
}

void applyIcons(QObject* root) {
    if (!root) return;
    applyOne(root);
    for (QObject* o : root->findChildren<QObject*>()) applyOne(o);
}

}  // namespace eda::ui::icons
