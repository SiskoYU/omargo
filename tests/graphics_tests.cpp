#include "graphics.h"

#include <QQuickWindow>
#include <QSignalSpy>
#include <QTest>

class GraphicsTests : public QObject {
    Q_OBJECT

private slots:
    // The apps that Omargo opens have the card like before. This goes first: after a window
    // there is no choice any more.
    void drawsWithoutTheCardOnlyWhenTold() {
        QVERIFY(!Graphics::startsWithout());
        QVERIFY(QQuickWindow::sceneGraphBackend() != "software");
        qputenv("OMARGO_WITHOUT_GRAPHICS_CARD", "1");
        QVERIFY(Graphics::startsWithout());
        QCOMPARE(QQuickWindow::sceneGraphBackend(), QString("software"));
        QVERIFY(!qEnvironmentVariableIsSet("OMARGO_WITHOUT_GRAPHICS_CARD"));
        QVERIFY(!Graphics::startsWithout());
    }
    // Without anyone listening for it, Qt ends the app here.
    void hearsOfAWindowThatCantBeDrawn() {
        Graphics graphics;
        QSignalSpy failed(&graphics, &Graphics::failed);
        QQuickWindow first, second;
        first.create();
        second.create();
        QVERIFY(failed.isEmpty());
        emit second.sceneGraphError(QQuickWindow::ContextNotAvailable, "No memory.");
        QCOMPARE(failed.size(), 1);
        // One new start is enough.
        emit first.sceneGraphError(QQuickWindow::ContextNotAvailable, "No memory.");
        QCOMPARE(failed.size(), 1);
    }
};

QTEST_MAIN(GraphicsTests)
#include "graphics_tests.moc"
