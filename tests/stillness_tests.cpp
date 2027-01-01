#include <QtTest>

#include <functional>

#include "stillness.h"

namespace {

// Looks every 45 ms, and says after how many it was still.
int until(Stillness::Restless *restless, const std::function<QList<int>(int when)> &changed, bool moved = false, const QList<int> &already = {}) {
    Stillness stillness(restless, moved, already);
    for (int when = 45;; when += 45)
        if (stillness.isStill(changed(when), when))
            return when;
}

QList<int> squares(int from, int count) {
    QList<int> all;
    for (int i = 0; i < count; ++i)
        all << from + i;
    return all;
}

} // namespace

class StillnessTests : public QObject {
    Q_OBJECT

private slots:
    void waitsForWhatTheStepDoes() {
        Stillness::Restless restless;
        // A menu that slides open for a fifth of a second.
        const int menu = until(&restless, [](int when) { return when > 90 && when < 300 ? squares(0, 40) : QList<int>(); });
        QVERIFY(menu >= 300 && menu < 400);
        // Nothing at all happens.
        QVERIFY(until(&restless, [](int) { return QList<int>(); }) > 350);
        // It was all over by the first look.
        QCOMPARE(until(&restless, [](int) { return QList<int>(); }, true), 45);
        QCOMPARE(until(&restless, [](int) { return QList<int>(); }, false, squares(7, 1)), 45);
        // A caret.
        QCOMPARE(until(&restless, [](int) { return squares(7, 2); }), 45);
        QVERIFY(restless.isEmpty());
    }

    void waitsForAVideoOnlyOnce() {
        Stillness::Restless restless;
        const auto video = [](int) { return squares(100, 60); };
        QVERIFY(until(&restless, video) > 1300);
        QCOMPARE(restless.size(), 60);
        QVERIFY(until(&restless, video) < 450);
        // And still for what the step does next to it.
        const int menu = until(&restless, [](int when) { return squares(100, 60) + (when > 90 && when < 600 ? squares(0, 40) : QList<int>()); });
        QVERIFY(menu >= 600 && menu < 700);
        // At once when that was there already.
        QCOMPARE(until(&restless, video, true), 45);
        QCOMPARE(until(&restless, video, false, squares(0, 160)), 45);
        // But that the video moved says nothing about the step.
        const int alone = until(&restless, video, false, squares(99, 61));
        QVERIFY(alone > 350 && alone < 450);
    }

    // A video doesn't change everywhere all the time.
    void knowsWhatMovesMostOfTheTime() {
        Stillness::Restless restless;
        const auto flickers = [](int when) {
            QList<int> now;
            for (int i = 0; i < 60; ++i)
                if ((when / 45 + i) % 4)
                    now << i;
            return now;
        };
        QVERIFY(until(&restless, flickers) > 1300);
        QVERIFY(until(&restless, flickers) < 450);
    }

    void whatStopsCountsAgain() {
        Stillness::Restless restless;
        const auto video = [](int) { return squares(100, 60); };
        until(&restless, video);
        // It was paused, and then a step opens something there.
        until(&restless, [](int) { return QList<int>(); });
        until(&restless, [](int) { return QList<int>(); });
        QVERIFY(restless.isEmpty());
        const int menu = until(&restless, [](int when) { return when < 600 ? squares(100, 60) : QList<int>(); });
        QVERIFY(menu >= 600 && menu < 700);
    }

    // A page that takes its time isn't something that moves by itself.
    void aSlowPageIsNoVideo() {
        Stillness::Restless restless;
        QVERIFY(until(&restless, [](int when) { return when < 800 ? squares(0, 200) : when > 1100 ? squares(300, 40) : squares(500, 5); }) > 1300);
        QVERIFY(!restless.contains(0));
        QVERIFY(!restless.contains(300));
    }
};

QTEST_MAIN(StillnessTests)
#include "stillness_tests.moc"
