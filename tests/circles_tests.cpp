#include <QtTest>

#include "circles.h"

class CirclesTests : public QObject {
    Q_OBJECT

private slots:
    void knowsWhereItWasBefore() {
        Circles circles;
        QCOMPARE(circles.add("list", "open the first"), 1);
        QCOMPARE(circles.add("page", "back"), 1);
        QCOMPARE(circles.add("list", "open the first"), 2);
        QCOMPARE(circles.add("page", "back"), 2);
        // Another choice at the same point is something else.
        QCOMPARE(circles.add("list", "open the second"), 1);
        QCOMPARE(circles.add("list", "open the first"), 3);
        circles.clear();
        QCOMPARE(circles.add("list", "open the first"), 1);
    }

    void theSameStepMayGetFurther() {
        Circles circles;
        for (int i = 0; i < 20; ++i) {
            QCOMPARE(circles.add("page " + QByteArray::number(i), "next"), 1);
            QCOMPARE(circles.round(), 0);
        }
        // Nobody can say whether it was there before.
        for (int i = 0; i < 20; ++i)
            QCOMPARE(circles.add({}, "next"), 1);
    }

    void asksOnceInSoManyRounds_data() {
        QTest::addColumn<QByteArray>("steps");
        QTest::addColumn<QList<int>>("found"); // After which step, and how long.
        QTest::newRow("two in turn") << QByteArray("ababab") << QList<int>{6, 2};
        QTest::newRow("three") << QByteArray("xabcabcabc") << QList<int>{10, 3};
        QTest::newRow("four") << QByteArray("abcdabcdabcd") << QList<int>{12, 4};
        QTest::newRow("one of them twice") << QByteArray("aabaabaab") << QList<int>{9, 3};
        QTest::newRow("only twice") << QByteArray("abcabcd") << QList<int>{};
        QTest::newRow("one and the same") << QByteArray("aaaaaaaaaaaa") << QList<int>{};
        QTest::newRow("it goes on") << QByteArray("abababababab") << QList<int>{6, 2, 12, 2};
        QTest::newRow("five is work") << QByteArray("abcdeabcdeabcde") << QList<int>{};
    }
    void asksOnceInSoManyRounds() {
        QFETCH(QByteArray, steps);
        QFETCH(QList<int>, found);
        Circles circles;
        QList<int> now;
        for (int i = 0; i < steps.size(); ++i) {
            circles.add({}, steps.mid(i, 1));
            if (const int length = circles.round())
                now << i + 1 << length;
        }
        QCOMPARE(now, found);
    }
};

QTEST_MAIN(CirclesTests)
#include "circles_tests.moc"
