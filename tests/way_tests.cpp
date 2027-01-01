#include <QtTest>

#include "way.h"

namespace {

// One beside the other, and the second is higher up and standing on its side.
const QRect left(0, 700, 2000, 1000), right(2000, 0, 1000, 2000);
const QList<QRect> screens{left, right};
const QRectF anywhere(-100000, -100000, 200000, 200000);

Way::Asked through(const QList<QPointF> &points, const QString &front = {}, int takes = 1000) {
    Way::Asked asked;
    asked.points = points;
    asked.front = front;
    asked.takes = takes;
    return asked;
}
Way off(const Way::Asked &asked, double reach = 100) {
    Way way(asked, QPointF(50, 50), reach, screens);
    way.begin(1, 1000);
    return way;
}
QPointF placeOf(const Way::Place &at) { return {at.x, at.y}; }
double lengthOf(const QPointF &of) { return std::hypot(of.x(), of.y()); }

} // namespace

class WayTests : public QObject {
    Q_OBJECT

private slots:
    // It comes in on the left, goes over both, and nothing of it is left at the end.
    void fliesFromOneScreenToTheNextAndOff() {
        const Way way = off(through({{-20, 1200}, {1000, 1100}, {2500, 900}, {3010, 850}}, "right", 4000));
        QVERIFY(way.isValid() && way.leaves() && !way.isEndless());
        QCOMPARE(way.ends(), qint64(5000));
        QVERIFY(way.reaches(left) && way.reaches(right) && !way.reaches(QRectF(0, 5000, 100, 100)));
        QVERIFY(!way.at(1000, left).here && !way.at(1000, right).here);
        QVERIFY(way.at(2000, left).here && !way.at(2000, right).here);
        QVERIFY(!way.at(4300, left).here && way.at(4300, right).here);
        bool both = false;
        double last = -1000;
        for (int now = 1000; now <= 5000; now += 20) {
            const Way::Place on = way.at(now, left), other = way.at(now, right);
            QCOMPARE(placeOf(on), placeOf(other));
            both |= on.here && other.here;
            QVERIFY(on.x > last && std::abs(on.turned) < 25 && on.flip == 1);
            last = on.x;
        }
        QVERIFY(both);
        const Way::Place end = way.at(5000, right);
        QVERIFY(end.over && !end.here && end.x >= 3100 && end.x < 3115);
        QCOMPARE(placeOf(way.at(99999, right)), placeOf(end));
    }

    // Far outside there is nothing to see, so nobody waits for it, and just over the edge it
    // would still be there for a part.
    void endsWhereNothingOfItIsLeft_data() {
        QTest::addColumn<QPointF>("from");
        QTest::addColumn<QPointF>("to");
        QTest::addColumn<QPointF>("last");
        QTest::newRow("far to the right") << QPointF(2500, 500) << QPointF(9000, 500) << QPointF(3100, 500);
        QTest::newRow("only just over it") << QPointF(2500, 500) << QPointF(3001, 500) << QPointF(3100, 500);
        QTest::newRow("over the top of the low one") << QPointF(500, 1000) << QPointF(500, 690) << QPointF(500, 600);
        QTest::newRow("past the one beside it") << QPointF(1000, 1000) << QPointF(5000, 1000) << QPointF(3100, 1000);
        QTest::newRow("on the screen") << QPointF(500, 1000) << QPointF(900, 1000) << QPointF(900, 1000);
    }
    void endsWhereNothingOfItIsLeft() {
        QFETCH(QPointF, from);
        QFETCH(QPointF, to);
        QFETCH(QPointF, last);
        const Way out = off(through({from, to})), in = off(through({to, from}));
        const QPointF end = placeOf(out.at(2000, anywhere)), begin = placeOf(in.at(1000, anywhere));
        QVERIFY2(QLineF(end, last).length() < 6 && QLineF(begin, last).length() < 6, qPrintable(QString("%1,%2").arg(end.x()).arg(end.y())));
        QCOMPARE(out.leaves(), to != last);
        QVERIFY(!in.leaves());
    }

    // At one speed, and it only slows down where they see it stop.
    void goesAtOneSpeed() {
        const Way through_ = off(through({{-500, 1000}, {1000, 1000}, {3500, 1000}})), stays = off(through({{100, 1000}, {900, 1000}}));
        const auto step = [](const Way &way, int now) { return way.at(now + 10, anywhere).x - way.at(now, anywhere).x; };
        QVERIFY(qAbs(step(through_, 1000) - step(through_, 1500)) < 2 && qAbs(step(through_, 1980) - step(through_, 1500)) < 2);
        QVERIFY(step(stays, 1000) < step(stays, 1500) / 4 && step(stays, 1980) < step(stays, 1500) / 4);
        QCOMPARE(placeOf(stays.at(3000, left)), QPointF(900, 1000));
        QVERIFY(stays.at(3000, left).here && stays.at(3000, left).over && !stays.leaves());
        // By itself it takes as long as suits how far that is.
        QVERIFY(off(through({{100, 1000}, {900, 1000}}, {}, 0)).takes() < off(through({{100, 1000}, {2900, 1000}}, {}, 0)).takes());
    }

    void turnsWithWhereItGoes() {
        const auto halfway = [](const QList<QPointF> &points, const QString &front) { return off(through(points, front)).at(1500, anywhere); };
        const QPointF a(500, 1200);
        const auto is = [](const Way::Place &at, double turned, double flip) { return std::abs(at.turned - turned) < 1 && std::abs(at.flip - flip) < 0.01; };
        QVERIFY(is(halfway({a, {900, 1200}}, "right"), 0, 1));
        QVERIFY(is(halfway({a, {900, 800}}, "right"), -45, 1));
        // To the left it is as in a mirror, and not on its head.
        QVERIFY(is(halfway({a, {100, 1200}}, "right"), 0, -1));
        QVERIFY(is(halfway({a, {100, 800}}, "right"), 45, -1));
        QVERIFY(is(halfway({a, {900, 1200}}, "left"), 0, -1));
        QVERIFY(is(halfway({a, {100, 1200}}, "left"), 0, 1));
        QVERIFY(is(halfway({a, {500, 800}}, "up"), 0, 1));
        QVERIFY(is(halfway({a, {900, 1200}}, "up"), 90, 1));
        QVERIFY(is(halfway({a, {500, 1600}}, "down"), 0, 1));
        QVERIFY(is(halfway({a, {100, 800}}, {}), 0, 1));
    }

    // Nothing jumps from one picture to the next, wherever it goes.
    void turnsSmoothly_data() {
        QTest::addColumn<QList<QPointF>>("points");
        QTest::addColumn<bool>("circles");
        QTest::newRow("round and back") << QList<QPointF>{{300, 1400}, {1000, 1400}, {1300, 1150}, {1000, 900}, {300, 900}} << false;
        QTest::newRow("a loop") << QList<QPointF>{{300, 1400}, {1000, 1400}, {1300, 1150}, {1000, 900}, {700, 1150}, {1000, 1400}, {1700, 1400}} << true;
        QTest::newRow("zigzag") << QList<QPointF>{{300, 1400}, {600, 900}, {900, 1400}, {1200, 900}, {1500, 1400}} << false;
        QTest::newRow("sharp") << QList<QPointF>{{300, 1400}, {1700, 1400}, {300, 1390}} << false;
    }
    void turnsSmoothly() {
        QFETCH(QList<QPointF>, points);
        QFETCH(bool, circles);
        for (const QString front : {"right", "left", "up"}) {
            const Way way = off(through(points, front, 5000));
            double most = 0, widest = 0, farthest = 0, thinnest = 1;
            Way::Place last = way.at(1000, anywhere);
            for (int now = 1016; now <= 6000; now += 16) {
                const Way::Place at = way.at(now, anywhere);
                most = qMax(most, std::abs(at.turned - last.turned));
                widest = qMax(widest, std::abs(at.flip - last.flip));
                farthest = qMax(farthest, QLineF(placeOf(at), placeOf(last)).length());
                thinnest = qMin(thinnest, std::abs(at.flip));
                last = at;
            }
            QVERIFY2(most < 16 && widest < 0.35 && farthest < 30, qPrintable(QString("%1: %2 degrees, %3, %4").arg(front).arg(most).arg(widest).arg(farthest)));
            // In a loop it goes over its head, and then it doesn't turn round.
            QVERIFY(!circles || thinnest == 1);
            QVERIFY(!circles || std::abs(std::abs(last.turned - way.at(1000, anywhere).turned) - 360) < 5);
        }
    }

    void goesOnAndOn() {
        Way::Asked asked = through({{500, 1200}, {900, 1000}, {1300, 1200}, {900, 1400}, {500, 1200}}, "right");
        asked.times = 0;
        const Way round = off(asked);
        QVERIFY(round.isEndless() && !round.leaves() && round.ends() == 0);
        QVERIFY(QLineF(placeOf(round.at(1999, left)), placeOf(round.at(2001, left))).length() < 12);
        QVERIFY(QLineF(placeOf(round.at(1300, left)), placeOf(round.at(901300, left))).length() < 1 && !round.at(901300, left).over);
        asked.times = 3;
        QCOMPARE(off(asked).ends(), qint64(4000));
        QVERIFY(off(asked).at(4000, left).over);
    }

    void goesBackTheSameWay() {
        Way::Asked asked = through({{300, 1200}, {1700, 1200}}, "right");
        asked.back = true;
        asked.sizes = {1, 0.5};
        const Way way = off(asked);
        QCOMPARE(way.ends(), qint64(3000));
        const Way::Place going = way.at(1400, left), coming = way.at(2600, left);
        QVERIFY(QLineF(placeOf(going), placeOf(coming)).length() < 3 && std::abs(going.size - coming.size) < 0.01);
        QVERIFY(going.flip == 1 && coming.flip == -1);
        QCOMPARE(way.at(2000, left).size, 0.5);
        QCOMPARE(placeOf(way.at(3000, left)), QPointF(300, 1200));
        double widest = 0;
        for (int now = 1016; now < 3000; now += 16)
            widest = qMax(widest, std::abs(way.at(now, left).flip - way.at(now - 16, left).flip));
        QVERIFY2(widest < 0.45, qPrintable(QString::number(widest)));
    }

    void waitsAndStops() {
        Way::Asked asked = through({{300, 1200}, {1700, 1200}, {2900, 1200}});
        asked.waits = 500;
        asked.times = 0;
        Way way = off(asked);
        QCOMPARE(placeOf(way.at(1400, left)), QPointF(300, 1200));
        QVERIFY(way.at(1400, left).here && !way.at(1400, left).over);
        const QPointF there = placeOf(way.at(2000, left));
        way.stop(2000);
        QVERIFY(!way.isEndless() && !way.leaves() && way.ends() == 2000);
        QCOMPARE(placeOf(way.at(5000, left)), there);
        QVERIFY(way.at(5000, left).over && way.at(5000, left).here);
    }

    // A heart that beats stays where it is.
    void becomesLargerWhereItIs() {
        Way::Asked asked = through({{500, 1000}});
        asked.sizes = {1, 1.4, 1};
        asked.times = 0;
        const Way way = off(asked);
        QCOMPARE(placeOf(way.at(1500, left)), QPointF(500, 1000));
        QVERIFY2(std::abs(way.at(1500, left).size - 1.4) < 0.02, qPrintable(QString::number(way.at(1500, left).size)));
        QVERIFY(way.at(1000, left).size == 1 && way.at(1500, left).here && way.reaches(left) && !way.reaches(right));
    }

    // After a loop it has gone all the way round, and doesn't do that once more to turn back.
    void turnsTheShortWayRound() {
        for (const QString front : {"right", "left", "up"}) {
            Way::Asked asked = through({{300, 1400}, {1000, 1400}, {1300, 1150}, {1000, 900}, {700, 1150}, {1000, 1400}, {1700, 1400}}, front, 5000);
            asked.back = true;
            const Way way = off(asked);
            // In the last part of each way, where it is straight on.
            for (const int from : {5300, 10300}) {
                double turned = 0;
                for (int now = from + 16; now < from + 690; now += 16)
                    turned += std::abs(way.at(now, left).turned - way.at(now - 16, left).turned);
                QVERIFY2(turned < (front == "up" ? 200 : 30), qPrintable(QString("%1 from %2: %3").arg(front).arg(from).arg(turned)));
            }
        }
    }

    void isStillTheSameWay() {
        Way way = off(through({{300, 1200}, {2900, 1200}, {3100, 1200}}, "left"));
        QVERIFY(way.sideways() && !off(through({{1, 800}, {5, 900}}, "up")).sideways() && !off(through({{1, 800}, {5, 900}})).sideways());
        Way other = way;
        QVERIFY(way.isTogether(other));
        // What is larger is off the screen only farther on.
        const Way large = way.reaching(400, screens, 1500);
        QVERIFY(large.id() == way.id() && !large.isTogether(way) && large.leaves());
        QVERIFY(large.at(2500, right).x >= 3400 && way.at(2500, right).x < 3115);
        other.stop(1500);
        QVERIFY(other.isStopped() && !way.isTogether(other) && other == way);
        QVERIFY(way.reaching(400, screens, 1500).stopped() == 0 && other.reaching(400, screens, 1500).stopped() == 1500);
        // At the end there is nothing left to stop.
        way.stop(9000);
        QVERIFY(!way.isStopped() && way.leaves());
    }

    // What becomes larger on its way is where it was at that moment, and goes on from there:
    // also when its ends are farther off now, and it has been going for a while.
    void goesOnWhereItIsWhenItIsLarger_data() {
        QTest::addColumn<QList<QPointF>>("points");
        QTest::addColumn<int>("takes");
        QTest::addColumn<int>("times");
        QTest::addColumn<bool>("back");
        const QList<QPointF> over{{-300, 1200}, {3300, 1200}}, bends{{-300, 900}, {600, 1500}, {2400, 300}, {3300, 1200}}, into{{-300, 1200}, {1500, 1200}}, round{{500, 1000}, {900, 1400}, {1300, 1000}, {900, 800}, {500, 1000}};
        QTest::newRow("over and over") << over << 0 << 0 << false;
        QTest::newRow("to and fro") << over << 0 << 0 << true;
        QTest::newRow("bends") << bends << 0 << 0 << false;
        QTest::newRow("bends, in a set time") << bends << 7000 << 0 << true;
        QTest::newRow("comes in") << into << 0 << 3 << true;
        QTest::newRow("round") << round << 4000 << 0 << false;
        QTest::newRow("in one place") << QList<QPointF>{{500, 1000}} << 400 << 0 << true;
    }
    void goesOnWhereItIsWhenItIsLarger() {
        QFETCH(QList<QPointF>, points);
        QFETCH(int, takes);
        QFETCH(int, times);
        QFETCH(bool, back);
        Way::Asked asked = through(points, "right", takes);
        asked.times = times;
        asked.back = back;
        asked.waits = 500;
        if (points.size() == 1)
            asked.sizes = {1, 1.5};
        Way way(asked, {50, 50}, 100, screens);
        way.begin(1, 1000000);
        for (qint64 now = 1000000; now < 1061000; now += 1310) {
            const Way large = way.reaching(260, screens, now);
            const Way::Place was = way.at(now, anywhere), is = large.at(now, anywhere);
            const QString what = QString("after %1: from %2,%3 to %4,%5").arg(now - 1000000).arg(was.x).arg(was.y).arg(is.x).arg(is.y);
            // Off the screen nobody sees where it comes from, and right at the edge it turns.
            const bool isSeen = now > 1000500 && !(was.over && way.at(now, left).x < 0), isWell = was.x > 700 && was.x < points.last().x() - 700;
            if (isSeen)
                QVERIFY2(lengthOf(placeOf(was) - placeOf(is)) < 4 && (!isWell || std::abs(was.flip - is.flip) < 0.1) && std::abs(was.size - is.size) < 0.02, qPrintable(what));
            QCOMPARE(is.over, was.over);
            QVERIFY(large.takes() == way.takes() && large.id() == way.id() && large.isEndless() == way.isEndless());
            // It goes the same way from there.
            const Way::Place soon = way.at(now + 60, anywhere), then = large.at(now + 60, anywhere);
            QVERIFY2(now < 1000500 || lengthOf(placeOf(soon) - placeOf(then)) < 25 || back || times == 0, qPrintable(what));
            Way still = way;
            still.stop(now);
            const Way stays = still.reaching(260, screens, now + 90000);
            QVERIFY(!isSeen || lengthOf(placeOf(still.at(now + 90000, anywhere)) - placeOf(stays.at(now + 90000, anywhere))) < 4);
            QCOMPARE(stays.isStopped(), still.isStopped());
        }
    }

    // What is drawn at it later is put where that would have been at first, and back.
    void whereAPointOfItIs() {
        Way::Asked asked = through({{300, 1200}, {1500, 1000}}, "right", 1000);
        asked.sizes = {1, 0.5};
        const Way way = off(asked);
        // At the end: half as large, and a little turned to where it went.
        const QPointF nose = way.shown({150, 50}, 9000), middle = way.shown({50, 50}, 9000);
        QVERIFY(lengthOf(middle - QPointF(1500, 1000)) < 1 && std::abs(lengthOf(nose - middle) - 50) < 0.5 && nose.x() > 1540 && nose.y() < 999);
        for (const QPointF &at : {QPointF(150, 50), QPointF(-20, 90), QPointF(50, 50)})
            QVERIFY(lengthOf(way.drawn(way.shown(at, 9000), 9000) - at) < 0.01);
        // As in a mirror on its way back.
        const Way back = off(through({{1500, 1200}, {300, 1200}}, "right", 1000));
        QVERIFY(back.shown({150, 50}, 9000).x() < 210 && lengthOf(back.drawn(back.shown({150, 70}, 9000), 9000) - QPointF(150, 70)) < 0.01);
    }

    void nothingToGoBy() {
        QVERIFY(!Way().isValid() && !Way().reaches(left) && !Way().at(5, left).here && !Way().leaves());
        QVERIFY(!Way(through({}), {}, 10, screens).isValid() && !Way(through({{1, 1}}), {}, 10, {}).isValid());
        // All in one place: it is there, and that is all.
        const Way still = off(through({{500, 1000}, {500, 1000}}, "right"));
        QCOMPARE(placeOf(still.at(1500, left)), QPointF(500, 1000));
        QVERIFY(still.at(9000, left).over && still.at(9000, left).turned == 0);
        QVERIFY(off(through({{1, 800}, {5, 900}})) == off(through({{1, 800}, {5, 900}})) && !(off(through({{1, 800}, {5, 900}})) == off(through({{1, 800}, {5, 901}}))));
    }
};

QTEST_GUILESS_MAIN(WayTests)
#include "way_tests.moc"
