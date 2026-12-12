// Qt Widgets: application object, main window with a model/view table, event
// loop, timer delivery and cross-thread queued invocation (offscreen platform).
#include <QApplication>
#include <QMainWindow>
#include <QMetaObject>
#include <QStandardItemModel>
#include <QTableView>
#include <QThread>
#include <QTimer>

#include <atomic>
#include <thread>

#include "DepCheck.h"

using depcheck::check;

int main(int argc, char** argv) {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    std::printf("Qt runtime %s (compiled against %s), platform '%s'\n", qVersion(), QT_VERSION_STR,
                qPrintable(QGuiApplication::platformName()));
    check(QString(qVersion()) == QStringLiteral("6.11.3"), "Qt runtime version is 6.11.3");

    QMainWindow w;
    QStandardItemModel model(1000, 3);
    for (int r = 0; r < 1000; ++r) model.setData(model.index(r, 0), r);
    QTableView view;
    view.setModel(&model);
    w.setCentralWidget(&view);
    w.resize(800, 600);
    w.show();
    check(view.model()->rowCount() == 1000, "model/view table with 1000 rows");

    bool timerFired = false, crossThread = false;
    QTimer::singleShot(10, [&] { timerFired = true; });
    std::thread worker([&] {
        QMetaObject::invokeMethod(&app, [&] { crossThread = QThread::currentThread() == app.thread(); }, Qt::QueuedConnection);
    });
    worker.join();
    QTimer::singleShot(200, &app, &QApplication::quit);
    app.exec();
    check(timerFired, "event loop delivers timers");
    check(crossThread, "worker-thread invocation runs on the GUI thread");
    return depcheck::finish("dep_qt_widgets");
}
