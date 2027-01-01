#include <QJsonArray>
#include <QJsonDocument>
#include <QPainter>
#include <QtTest>

#include "scene.h"
#include "sceneitem.h"

namespace {

QJsonObject json(const QByteArray &text) { return QJsonDocument::fromJson(text).object(); }
Scene made(const QByteArray &parts, const QByteArray &more = {}) {
    QString error;
    const Scene scene = Scene::read(json("{\"parts\":[" + parts + "]" + more + "}"), &error);
    if (!error.isEmpty())
        QTest::qFail(qPrintable(error), __FILE__, __LINE__);
    return scene;
}
int covered(const QImage &picture) {
    int count = 0;
    for (int y = 0; y < picture.height(); ++y)
        for (int x = 0; x < picture.width(); ++x)
            count += qAlpha(picture.pixel(x, y)) > 128;
    return count;
}
const QSize size(200, 150);

} // namespace

class SceneTests : public QObject {
    Q_OBJECT

private slots:
    void everyShapeIsDrawn_data() {
        QTest::addColumn<QByteArray>("part");
        QTest::newRow("box") << QByteArray(R"({"shape":"box","size":"2,1,1"})");
        QTest::newRow("a cube") << QByteArray(R"({"shape":"box","size":1})");
        QTest::newRow("ball") << QByteArray(R"({"shape":"ball","size":"1"})");
        QTest::newRow("egg") << QByteArray(R"({"shape":"ball","size":[1,2,1]})");
        QTest::newRow("cylinder") << QByteArray(R"({"shape":"cylinder","size":"2,0.5","along":"y"})");
        QTest::newRow("cone") << QByteArray(R"({"shape":"cone","size":"2 0.5"})");
        QTest::newRow("tube") << QByteArray(R"({"shape":"tube","size":"2,1,0.8","cut":90})");
        QTest::newRow("ring") << QByteArray(R"({"shape":"ring","size":"1,0.3","along":"z"})");
        QTest::newRow("turned") << QByteArray(R"({"shape":"turned","outline":"-2,1 0,1.4 2,0.8","size":"0.1","cut":110})");
        QTest::newRow("turned, as a list") << QByteArray(R"({"shape":"turned","outline":[[-2,1],[0,1.4],[2,0.8]]})");
        QTest::newRow("blades") << QByteArray(R"({"shape":"blades","size":"0.4,0.3,1.5,18","spins":true})");
        QTest::newRow("plate") << QByteArray(R"({"shape":"plate","outline":"0,0 4,0 4,1 1,1 1,4 0,4","size":"0.5"})");
        QTest::newRow("glass") << QByteArray(R"({"shape":"ball","size":"1","glass":true})");
        QTest::newRow("copies") << QByteArray(R"({"shape":"cylinder","size":"1,0.2","at":"0,1,0","copies":8,"around":"x"})");
        QTest::newRow("askew") << QByteArray(R"({"shape":"box","size":"2,0.2,1","turn":"0,0,45"})");
    }
    void everyShapeIsDrawn() {
        QFETCH(QByteArray, part);
        const Scene scene = made(part);
        for (const double side : {0.0, 90.0, 200.0}) {
            Scene::View view = scene.rest();
            view.side = side;
            const QImage picture = scene.picture(size, view);
            QCOMPARE(picture.size(), size);
            const bool seenThrough = part.contains("glass");
            QVERIFY2(seenThrough ? qAlpha(picture.pixel(100, 75)) > 20 && qAlpha(picture.pixel(100, 75)) < 200 : covered(picture) > 300, qPrintable(QString::number(covered(picture))));
        }
    }

    // Nothing of it falls outside, whichever way it turns.
    void itFits_data() {
        QTest::addColumn<QByteArray>("more");
        QTest::newRow("to and fro") << QByteArray();
        QTest::newRow("all the way round") << QByteArray(R"(,"turns":true)");
        QTest::newRow("from above") << QByteArray(R"(,"turns":true,"seen_from":"10,70")");
    }
    void itFits() {
        QFETCH(QByteArray, more);
        const Scene scene = made(R"({"shape":"box","size":"6,1,1"},{"shape":"ball","size":"1","at":"4,2,0"})", more);
        for (int seconds = 0; seconds < 20; ++seconds) {
            const QImage picture = scene.picture(size, SceneItem::after(scene, seconds * 1000));
            for (int x = 0; x < size.width(); ++x)
                QVERIFY(qAlpha(picture.pixel(x, 0)) == 0 && qAlpha(picture.pixel(x, size.height() - 1)) == 0);
            for (int y = 0; y < size.height(); ++y)
                QVERIFY(qAlpha(picture.pixel(0, y)) == 0 && qAlpha(picture.pixel(size.width() - 1, y)) == 0);
            QVERIFY(covered(picture) > 1000);
        }
    }

    // Whatever side it is seen from, and however it lies, one sees what is inside.
    void itIsCutOpenWhereOneLooks() {
        for (const char *along : {"x", "y", "z"})
            for (const int side : {-120, -28, 40, 150, 200})
                for (const char *turn : {"0,0,0", "70,0,0", "0,0,180"}) {
                    if (*along == 'z' && side == 200)
                        continue; // Nearly along it: there it is open anyway.
                    const Scene scene = made(QString(R"({"shape":"tube","size":"6,2,1.8","cut":120,"color":"white","along":"%1","turn":"%2"},{"shape":"ball","size":"1.2","color":"red"})").arg(along, turn).toUtf8(),
                                             QString(R"(,"seen_from":"%1,15")").arg(side).toUtf8());
                    const QImage picture = scene.picture(size, scene.rest());
                    int red = 0;
                    for (int y = 0; y < size.height(); ++y)
                        for (int x = 0; x < size.width(); ++x) {
                            const QColor there = picture.pixelColor(x, y);
                            red += there.alpha() > 128 && there.red() > 2 * there.blue();
                        }
                    QVERIFY2(red > 250, qPrintable(QString("along %1 from %2, turned %3: %4").arg(along).arg(side).arg(turn).arg(red)));
                }
    }

    // What is in front is in front, and not what came last.
    void whatIsNearerCoversTheRest() {
        for (const bool redFirst : {true, false}) {
            const QByteArray red = R"({"shape":"box","size":"1,1,1","at":"0,0,2","color":"red"})", blue = R"({"shape":"box","size":"3,3,1","at":"0,0,-1","color":"blue"})";
            const Scene scene = made(redFirst ? red + ',' + blue : blue + ',' + red, R"(,"seen_from":"0,0")");
            const QColor middle = scene.picture(size, scene.rest()).pixelColor(100, 75);
            QVERIFY2(middle.red() > middle.blue(), qPrintable(middle.name()));
        }
    }

    void onlyWhatSpinsSpins() {
        for (const bool spins : {true, false}) {
            const Scene scene = made(QByteArray(R"({"shape":"box","size":"3,0.4,0.4","along":"z","spins":)") + (spins ? "true" : "false") + "}", R"(,"seen_from":"0,0")");
            Scene::View view = scene.rest();
            const QImage before = scene.picture(size, view);
            view.spun = 50;
            QCOMPARE(scene.picture(size, view) != before, spins);
        }
    }

    // Each label points at its own part, where that is seen.
    void labelsPointAtTheirPart() {
        const Scene scene = made(R"({"shape":"box","size":"1,1,1","at":"-3,0,0","color":"red","label":"Left"},{"shape":"ball","size":"0.6","color":"green"},
                                    {"shape":"box","size":"1,1,1","at":"3,0,0","color":"blue","label":"Right"})");
        QCOMPARE(scene.labels(), QStringList({"Left", "Right"}));
        for (const double aside : {0.0, 20.0}) {
            Scene::View view = scene.rest();
            view.side += aside;
            const QImage picture = scene.picture(size, view);
            const QList<QPointF> places = scene.places(size, view);
            QCOMPARE(places.size(), 2);
            const QColor left = picture.pixelColor(places[0].toPoint()), right = picture.pixelColor(places[1].toPoint());
            QVERIFY2(left.red() > left.blue() && right.blue() > right.red(), qPrintable(left.name() + ' ' + right.name()));
        }
    }

    void saysWhatIsWrong_data() {
        QTest::addColumn<QByteArray>("model");
        QTest::addColumn<QString>("why");
        QTest::newRow("no parts") << QByteArray(R"({"title":"Nothing"})") << "no parts";
        QTest::newRow("no such shape") << QByteArray(R"({"parts":[{"shape":"box","size":1},{"shape":"teapot"}]})") << "Part 2: shape is one of";
        QTest::newRow("no size") << QByteArray(R"({"parts":[{"shape":"cylinder"}]})") << "Part 1: give size as length,radius";
        QTest::newRow("nought") << QByteArray(R"({"parts":[{"shape":"box","size":"0,1,1"}]})") << "give size";
        QTest::newRow("no outline") << QByteArray(R"({"parts":[{"shape":"turned","size":"1"}]})") << "give outline";
        QTest::newRow("a line") << QByteArray(R"({"parts":[{"shape":"plate","outline":"0,0 1,1 2,2"}]})") << "at least three corners";
        QTest::newRow("too much") << QByteArray(R"({"parts":[{"shape":"ball","size":"1","at":"0,3,0","copies":90}]})") << "too many copies";
    }
    void saysWhatIsWrong() {
        QFETCH(QByteArray, model);
        QFETCH(QString, why);
        QString error;
        QVERIFY(Scene::read(json(model), &error).isEmpty());
        QVERIFY2(error.contains(why), qPrintable(error));
    }
    // A model can write anything: none of it may hang or crash.
    void strangeNumbersDoNoHarm() {
        for (const char *part : {R"({"shape":"plate","outline":"0,0 2,2 2,0 0,2","size":"1"})", R"({"shape":"turned","outline":"0,1 0,1 0,1"})", R"({"shape":"ring","size":"1,9"})",
                                 R"({"shape":"blades","size":"1,1,1,1"})", R"({"shape":"box","size":"1e99,1,1"})", R"({"shape":"ball","size":"-1","cut":900})", R"({"shape":"tube","size":"1,1,5"})",
                                 R"({"shape":"box","size":"1","copies":-4,"at":"nowhere","turn":"a,b"})", R"({"shape":"turned","outline":"2,1 1,-1 0,1","size":"7"})"}) {
            QString error;
            const Scene scene = Scene::read(json(QByteArray("{\"parts\":[") + part + "]}"), &error);
            if (!scene.isEmpty())
                QCOMPARE(scene.picture(size, scene.rest()).size(), size);
        }
        QVERIFY(made(R"({"shape":"box","size":"1"})").picture({}, {}).isNull());
    }

    // It is made in pieces, and nobody sees where one ends.
    void aLargeOneIsWhole() {
        const QSize large(1900, 1100);
        const Scene scene = made(R"({"shape":"box","size":"4,3,0.1","color":"blue"})", R"(,"seen_from":"0,0")");
        const QImage picture = scene.picture(large, scene.rest());
        QCOMPARE(picture.size(), large);
        int rows = 0;
        for (int y = 0; y < large.height(); ++y) {
            const QColor here = picture.pixelColor(large.width() / 2, y);
            if (here.alpha() == 0)
                continue;
            ++rows;
            if (const QColor other = picture.pixelColor(large.width() / 2, large.height() / 2); here.alpha() == 255 && (qAbs(here.blue() - other.blue()) > 30 || qAbs(here.red() - other.red()) > 30))
                QFAIL(qPrintable(QString("row %1 is %2, and not %3").arg(y).arg(here.name(), other.name())));
        }
        QVERIFY2(rows > large.height() * 0.8, qPrintable(QString::number(rows)));
        QCOMPARE(picture.pixelColor(2, 2).alpha(), 0);
        // Hardly any rows at all.
        for (const int height : {1, 2, 3, 5})
            QCOMPARE(scene.picture({40, height}, scene.rest()).size(), QSize(40, height));
    }

    // To look at it: with OMARGO_TEST_PICTURES it is kept there.
    void anEngineWithItsNames() {
        const Scene scene = made(R"(
            {"shape":"turned","outline":"-3,1.55 -2.6,1.75 -1,1.8 0.5,1.65 1.6,1.4","size":"0.12","cut":110,"color":"white","label":"Casing"},
            {"shape":"blades","size":"0.45,0.4,1.5,22","at":"-2.4,0,0","color":"silver","spins":true,"label":"Fan"},
            {"shape":"cylinder","size":"5,0.16","at":"0.3,0,0","color":"gold","spins":true,"label":"Shaft"},
            {"shape":"blades","size":"0.22,0.4,0.95,30","at":"-1.5,0,0","color":"blue","spins":true,"label":"Compressor"},
            {"shape":"blades","size":"0.2,0.42,0.85,30","at":"-1.15,0,0","color":"blue","spins":true},
            {"shape":"cylinder","size":"0.7,0.16","at":"0,0.6,0","copies":10,"around":"x","color":"orange","label":"Combustion chamber"},
            {"shape":"blades","size":"0.25,0.35,0.85,28","at":"0.9,0,0","color":"red","spins":true,"label":"Turbine"},
            {"shape":"turned","outline":"1.4,1.05 2.2,0.95 2.9,0.75","size":"0.07","cut":110,"color":"copper","label":"Nozzle"})", R"(,"title":"Inside a turbofan engine")");
        SceneItem::Style style;
        style.font.setPixelSize(14);
        const QSize all(900, 560);
        const QImage picture = SceneItem::still(scene, all, style);
        QCOMPARE(picture.size(), all);
        // The names take their part, and the model all the rest.
        const QRectF room = SceneItem::room(scene, all, style);
        QVERIFY2(room.width() > all.width() * 0.5 && room.left() > 60, qPrintable(QString::number(room.width())));
        if (const QString path = qEnvironmentVariable("OMARGO_TEST_PICTURES"); !path.isEmpty())
            picture.save(path + "/engine.png");
        QElapsedTimer took;
        took.start();
        for (int i = 0; i < 5; ++i)
            QVERIFY(!scene.picture(room.size().toSize(), SceneItem::after(scene, i * 500)).isNull());
        qInfo("%lld triangles, %lld ms each", qint64(scene.triangles()), took.elapsed() / 5);
    }

    // On its way there is only the model, and how far that leans in the picture is known.
    void byItself() {
        const QByteArray plane = R"({"shape":"cylinder","size":"6,0.3","color":"red","label":"Body"})";
        const Scene scene = made(plane, R"(,"title":"Jet")"), flat = made(plane, R"(,"seen_from":"0,18")"), round = made(plane, R"(,"turns":true)");
        SceneItem::Style style;
        style.bare = true;
        QCOMPARE(SceneItem::room(scene, {300, 200}, style), QRectF(0, 0, 300, 200));
        const QSize all(300, 200);
        QImage picture(all, QImage::Format_ARGB32_Premultiplied);
        picture.fill(Qt::transparent);
        QPainter painter(&picture);
        SceneItem::draw(&painter, scene, all, scene.rest(), scene.picture(all, scene.rest()), style);
        painter.end();
        QVERIFY(qAlpha(picture.pixel(2, 2)) == 0 && covered(picture) > 500);
        // Where it is halfway, at either end.
        const auto heightAt = [&](int x) {
            double sum = 0, count = 0;
            for (int y = 0; y < picture.height(); ++y)
                if (qAlpha(picture.pixel(x, y)) > 128) {
                    sum += y;
                    ++count;
                }
            return sum / qMax(1.0, count);
        };
        const double leans = qRadiansToDegrees(std::atan((heightAt(240) - heightAt(60)) / 180));
        QVERIFY2(std::abs(leans - SceneItem::leanOf(scene)) < 2.5 && leans > 5, qPrintable(QString("%1, %2").arg(leans).arg(SceneItem::leanOf(scene))));
        QCOMPARE(SceneItem::leanOf(flat), 0.0);
        QCOMPARE(SceneItem::leanOf(round), 0.0);
        // It sways less than when it stands there to be looked at.
        for (int now = 0; now < 11000; now += 500)
            QVERIFY(std::abs(SceneItem::after(scene, now, true).side - scene.rest().side) < 10);
    }

    // The one that sets off shows the picture of the one that stood there, until it has its own.
    void goesOnWithThePicture() {
        const QVariantMap model = QJsonDocument::fromJson(R"({"parts":[{"shape":"box","size":"2,1,1","color":"red"}]})").object().toVariantMap();
        const auto shows = [](SceneItem &item) {
            QImage picture(200, 120, QImage::Format_ARGB32_Premultiplied);
            picture.fill(Qt::transparent);
            QPainter painter(&picture);
            item.paint(&painter);
            painter.end();
            return covered(picture) > 500;
        };
        struct Shown : SceneItem {
            using SceneItem::classBegin, SceneItem::componentComplete;
        };
        const auto begin = [&model](Shown *item, bool goesOn) {
            item->classBegin();
            item->setSize({200, 120});
            item->setProperty("bare", true);
            item->setProperty("goesOn", goesOn);
            item->setModel(model);
            item->componentComplete();
        };
        Shown stood, sets, fresh;
        begin(&stood, false);
        QTRY_VERIFY(shows(stood));
        begin(&sets, true);
        begin(&fresh, false);
        QVERIFY(shows(sets) && !shows(fresh));

        // Nobody sees it yet, and it still gets a picture of its own: it may be another by now.
        QVariantMap blue = model;
        blue["parts"] = QJsonDocument::fromJson(R"([{"shape":"box","size":"2,1,1","color":"blue"}])").array().toVariantList();
        const auto middle = [](SceneItem &item) {
            QImage picture(200, 120, QImage::Format_ARGB32_Premultiplied);
            picture.fill(Qt::transparent);
            QPainter painter(&picture);
            item.paint(&painter);
            painter.end();
            return picture.pixelColor(100, 60);
        };
        // The others go on turning, and a slow PC would have one of theirs ready after this one's.
        QTRY_VERIFY(shows(fresh));
        for (Shown *one : {&stood, &sets, &fresh})
            one->setVisible(false);
        QTest::qWait(300);
        Shown comes;
        comes.setVisible(false);
        comes.setProperty("bare", true);
        comes.classBegin();
        comes.setSize({200, 120});
        comes.setProperty("goesOn", true);
        comes.setModel(blue);
        comes.componentComplete();
        QVERIFY(middle(comes).red() > middle(comes).blue());
        QTRY_VERIFY(middle(comes).blue() > middle(comes).red());
        // The last one that was made is the one that they saw, and not the last that is there.
        Shown after;
        begin(&after, true);
        QVERIFY(middle(after).blue() > middle(after).red());
    }

    // For a moment it shows the one that was made for its panel, which has another shape.
    void isNotStretched() {
        const Scene ball = made(R"({"shape":"ball","size":"2","color":"red"})", "");
        SceneItem::Style style;
        style.bare = true;
        QImage picture(400, 120, QImage::Format_ARGB32_Premultiplied);
        picture.fill(Qt::transparent);
        QPainter painter(&picture);
        SceneItem::draw(&painter, ball, picture.size(), ball.rest(), ball.picture({120, 120}, ball.rest()), style);
        painter.end();
        QRect found;
        for (int y = 0; y < picture.height(); ++y)
            for (int x = 0; x < picture.width(); ++x)
                if (qAlpha(picture.pixel(x, y)) > 128)
                    found |= QRect(x, y, 1, 1);
        QVERIFY2(std::abs(found.width() - found.height()) < 6 && std::abs(found.center().x() - 200) < 4, qPrintable(QDebug::toString(found)));
    }
};

QTEST_MAIN(SceneTests)
#include "scene_tests.moc"
