// Phase 0 dependency validation: Qt Graphs (2D GraphsView and 3D Scatter3D) is
// deployable and instantiable with this Qt build. Charting itself is Phase 4.
#include <gtest/gtest.h>

#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickWindow>

namespace {

QString errorsOf(const QQmlComponent& c) {
    QString out;
    for (const auto& e : c.errors()) out += e.toString() + "\n";
    return out;
}

void expectCreates(const QByteArray& qml) {
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(qml, QUrl());
    ASSERT_TRUE(component.isReady()) << errorsOf(component).toStdString();
    std::unique_ptr<QObject> obj(component.create());
    ASSERT_NE(obj, nullptr) << errorsOf(component).toStdString();
}

}  // namespace

TEST(QtGraphs, GraphsView2DLineSeriesInstantiates) {
    expectCreates(R"(
        import QtQuick
        import QtGraphs
        Item {
            width: 400; height: 300
            GraphsView {
                anchors.fill: parent
                axisX: ValueAxis { max: 3 }
                axisY: ValueAxis { max: 3 }
                LineSeries { XYPoint { x: 0; y: 0 } XYPoint { x: 1; y: 2 } XYPoint { x: 3; y: 1 } }
            }
        })");
}

TEST(QtGraphs, Scatter3DInstantiates) {
    expectCreates(R"(
        import QtQuick
        import QtGraphs
        Item {
            width: 400; height: 300
            Scatter3D { anchors.fill: parent; Scatter3DSeries { } }
        })");
}

int main(int argc, char** argv) {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
