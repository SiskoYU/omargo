#include <QtTest>

#include <optional>

#include "desk.h"
#include "labels.h"
#include "lookout.h"

class LookoutTests : public QObject {
    Q_OBJECT

    // One window to look out in, with what is there from moment to moment.
    struct Post {
        FakeHyprland desktop;
        Hyprland hyprland{desktop.directory.path()};
        FakeEyes eyes{&hyprland, &desktop};
        bool may = true;
        Lookout lookout{&hyprland, &eyes, [this](const Window &) { return may; }, 10};
        QList<Lookout::Sight> found;
        std::function<QList<Element>(int reading)> scene;

        Post() {
            hyprland.follow();
            eyes.shows = [this] { return scene ? scene(int(eyes.readNamesOf.size())) : QList<Element>(); };
        }
        void start(const Lookout::Order &order) {
            lookout.start(order, [this](const Lookout::Sight &sight) { found << sight; });
        }
        Window window(int index) const { return hyprland.windows().value(index); }
    };
    static Element thing(const QString &role, const QString &name, bool enabled = true) {
        Element element = Desk::button(name, role);
        element.enabled = enabled;
        return element;
    }
    static Lookout::Order forWords(const QStringList &words, const QString &button = {}) {
        Lookout::Order order;
        order.words = words;
        order.button = button;
        return order;
    }

private slots:
    void saysWhatItSays_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("phrase");
        QTest::addColumn<bool>("says");
        QTest::addColumn<bool>("byNow");
        QTest::newRow("a word") << "Open file" << "open" << true << true;
        QTest::newRow("a part of a word") << "Opening" << "Open" << false << false;
        QTest::newRow("the end of a word") << "Reopen" << "open" << false << false;
        QTest::newRow("in order") << "Export complete (3 files)" << "Export complete" << true << true;
        QTest::newRow("in another order") << "Complete the export" << "Export complete" << false << false;
        QTest::newRow("words apart") << "Export is complete" << "Export complete" << false << false;
        QTest::newRow("accents") << "Téléchargement terminé" << "telechargement termine" << true << true;
        QTest::newRow("no spaces") << QString::fromUtf8("文件下载完成了") << QString::fromUtf8("下载完成") << true << true;
        QTest::newRow("all of it") << "100% done" << "100%" << true << true;
        QTest::newRow("more than all") << "1100% done" << "100%" << false << false;
        QTest::newRow("a number of files") << "100 files" << "100%" << false << false;
        QTest::newRow("halfway") << "45% complete" << "complete" << true << false;
        QTest::newRow("nearly") << "Export 99.5 % complete" << "complete" << true << false;
        QTest::newRow("none") << "0 failed, 312 passed" << "failed" << true << false;
        QTest::newRow("some") << "2 failed, 310 passed" << "failed" << true << true;
        QTest::newRow("none of a kind") << "0 tests failed" << "failed" << true << false;
        QTest::newRow("no such thing") << "No tests failed" << "failed" << true << false;
        QTest::newRow("some of a kind") << "10 tests failed" << "failed" << true << true;
        for (const auto &[text, phrase] : QList<QPair<const char *, const char *>>{{"Invoices 11/2026 exported", "exported"}, {"12/28 backup complete", "complete"}, {"Backup of 12/28 complete", "complete"},
                                                                                    {"Payroll 3/12: export complete", "export complete"}, {"12/28 backup complete", "12/28 backup complete"},
                                                                                    {"GPU 0 rendering complete", "complete"}, {"GPU 0 failed", "failed"}, {"Track 0 export finished", "finished"},
                                                                                    {"GPU 0 rendering complete", "GPU 0 rendering complete"}})
            QTest::newRow(text) << text << phrase << true << true;
        for (const auto &[text, phrase] : QList<QPair<const char *, const char *>>{{"3/5 uploads complete", "complete"}, {"40/200 complete", "complete"}, {"Finished with 0 tests failed", "failed"},
                                                                                    {"Results: 0 tests failed", "failed"}})
            QTest::newRow(text) << text << phrase << true << false;
        QTest::newRow("none, and then it went wrong") << "0 warnings. Build failed" << "failed" << true << true;
        QTest::newRow("because of none") << "No internet, failed" << "failed" << true << true;
        QTest::newRow("none of another") << "0 warnings, failed" << "failed" << true << true;
        QTest::newRow("some of all") << "1 of 5 uploads complete" << "complete" << true << false;
        QTest::newRow("some of all, short") << "3/5 complete" << "complete" << true << false;
        QTest::newRow("all of all") << "5 of 5 uploads complete" << "complete" << true << true;
        QTest::newRow("a day") << "On 1/12/2026: export complete" << "export complete" << true << true;
        QTest::newRow("another number") << "10 failed" << "failed" << true << true;
        QTest::newRow("not") << "Not installed" << "installed" << true << false;
        QTest::newRow("not yet") << "Not yet installed" << "installed" << true << false;
        QTest::newRow("dutch") << "Geen fouten" << "fouten" << true << false;
        QTest::newRow("nothing to say") << "..." << "?!" << false << false;
        QTest::newRow("denied once and then so") << "Not saved before. Saved now" << "saved" << true << true;
    }
    void saysWhatItSays() {
        QFETCH(QString, text);
        QFETCH(QString, phrase);
        QTEST(Labels::says(text, phrase), "says");
        QTEST(Labels::saysByNow(text, phrase), "byNow");
    }

    // Two that failed are enough to know, and two that are done aren't.
    void aPartCanSayItAlready() {
        QVERIFY(!Labels::saysByNow("2 of 5 tests failed", "failed"));
        QVERIFY(Labels::saysByNow("2 of 5 tests failed", "failed", false));
        QVERIFY(!Labels::saysByNow("0 of 5 tests failed", "failed", false));
        QVERIFY(!Labels::saysByNow("312 passed 0 tests failed", "failed", false));
        const QList<Element> seen{thing("text", "2 of 5 uploads failed")};
        QCOMPARE(Lookout::among({"failed", "uploads"}, {}, "Page", seen, nullptr, {"failed"}), QString("failed"));
        QCOMPARE(Lookout::among({"failed"}, {}, "Page", seen), QString());
    }

    void endsAtTheWord() {
        Post post;
        post.scene = [](int reading) { return QList<Element>{thing("text", "Working"), thing("text", reading < 3 ? "Please wait" : "Export complete")}; };
        post.start(forWords({"Failed", "Export complete"}));
        QTRY_COMPARE(post.found.size(), 1);
        QCOMPARE(post.found[0].what, Lookout::Sight::Word);
        QCOMPARE(post.found[0].word, QString("Export complete"));
        QCOMPARE(post.found[0].window.address, QString("0x2"));
        QVERIFY(!post.found[0].atOnce && !post.found[0].blind);
        QCOMPARE(post.eyes.readNamesOf.size(), 3);
        QTest::qWait(60);
        QCOMPARE(post.found.size(), 1);
        QCOMPARE(post.eyes.readNamesOf.size(), 3);
        QVERIFY(!post.lookout.isActive());
    }

    void theTitleCountsToo() {
        Post post;
        Lookout::Order order = forWords({"Page"});
        post.start(order);
        QTRY_COMPARE(post.found.size(), 1);
        QVERIFY(post.found[0].atOnce);
        // But that is nothing to press.
        order.button = "Page";
        order.most = 60;
        post.scene = [](int) { return QList<Element>{thing("text", "Page"), thing("button", "Page", false)}; };
        post.start(order);
        QTRY_COMPARE(post.found.size(), 2);
        QCOMPARE(post.found[1].what, Lookout::Sight::TooLate);
        QVERIFY(!post.found[1].blind);
    }

    void aButtonThatCanBePressed() {
        Post post;
        post.scene = [](int reading) {
            return QList<Element>{thing("text", "Open"), thing("button", "Open", reading > 3), thing("text", reading > 5 ? "Failed" : "")};
        };
        post.start(forWords({"Open", "Failed"}, "Open"));
        QTRY_COMPARE(post.found.size(), 1);
        QCOMPARE(post.found[0].word, QString("Open"));
        QVERIFY(post.found[0].only);
        QCOMPARE(post.eyes.readNamesOf.size(), 4);
        post.scene = [](int) { return QList<Element>{thing("button", "Open"), thing("link", "Open…")}; };
        post.start(forWords({"Open"}, "Open"));
        QTRY_COMPARE(post.found.size(), 2);
        QVERIFY(!post.found[1].only);
    }

    // A dialog that is only there for a moment can close while it is read.
    void goneWhileItWasRead() {
        Post post;
        post.scene = [&](int) {
            const QString now = post.eyes.readNamesOf.last();
            if (now == "0x2")
                post.desktop.tell("closewindow>>2");
            // Long enough for that to come through first.
            QTest::qWait(30);
            return QList<Element>{thing("text", now == "0x2" ? "Saving" : "Page")};
        };
        Lookout::Order order;
        order.gone = QStringList{"Saving"};
        order.most = 3000;
        post.start(order);
        QTRY_COMPARE(post.found.size(), 1);
        QCOMPARE(post.found[0].what, Lookout::Sight::Gone);
    }

    // It is about the window that was in front then, not whichever is by now.
    void goneIsAboutItsOwnWindow() {
        Post post;
        post.scene = [&](int) {
            const QString now = post.eyes.readNamesOf.last();
            return QList<Element>{thing("text", now == "0x2" ? "Loading" : "Results")};
        };
        Lookout::Order order;
        order.gone = QStringList{"Loading"};
        order.most = 400;
        post.start(order);
        QTRY_VERIFY(post.eyes.readNamesOf.size() > 1);
        post.desktop.bringForward("0x1");
        QTRY_COMPARE(post.found.size(), 1);
        QCOMPARE(post.found[0].what, Lookout::Sight::TooLate);
        // Closed is gone as well.
        post.desktop.bringForward("0x2");
        post.found.clear();
        order.most = 5000;
        post.start(order);
        const qsizetype read = post.eyes.readNamesOf.size();
        QTRY_VERIFY(post.eyes.readNamesOf.size() > read + 1);
        post.desktop.tell("closewindow>>2");
        QTRY_COMPARE(post.found.size(), 1);
        QCOMPARE(post.found[0].what, Lookout::Sight::Gone);
    }

    void goneIsSeenTwice() {
        Post post;
        const auto loading = [](bool there) { return QList<Element>{thing("button", "Menu"), thing("text", there ? "Loading 45%" : "Results")}; };
        post.scene = [loading](int reading) { return loading(reading != 3 && reading < 5); };
        Lookout::Order order;
        order.gone = QStringList{"Loading"};
        post.start(order);
        QTRY_COMPARE(post.found.size(), 1);
        QCOMPARE(post.found[0].what, Lookout::Sight::Gone);
        QCOMPARE(post.eyes.readNamesOf.size(), 6);

        // Never seen: it may still have to come up.
        post.scene = [loading](int) { return loading(false); };
        QElapsedTimer since;
        since.start();
        post.start(order);
        QTRY_COMPARE(post.found.size(), 2);
        QVERIFY(since.elapsed() >= 1500);

        // A list with gaps doesn't tell.
        post.eyes.readsAll = false;
        order.most = 1800;
        post.start(order);
        QTRY_COMPARE(post.found.size(), 3);
        QCOMPARE(post.found[2].what, Lookout::Sight::TooLate);
    }

    void looksOnlyWhereItMay() {
        Post post;
        post.may = false;
        Lookout::Order order = forWords({"Page"});
        order.most = 80;
        post.start(order);
        QTRY_COMPARE(post.found.size(), 1);
        QCOMPARE(post.found[0].what, Lookout::Sight::TooLate);
        QVERIFY(post.found[0].blind);
        QVERIFY(post.eyes.readNamesOf.isEmpty());
        // It became private while it was being read.
        post.may = true;
        post.eyes.shows = [&post] {
            post.may = false;
            return QList<Element>{thing("text", "Done")};
        };
        order.words = QStringList{"Done"};
        post.start(order);
        QTRY_COMPARE(post.found.size(), 2);
        QCOMPARE(post.found[1].what, Lookout::Sight::TooLate);
        QCOMPARE(post.eyes.readNamesOf.size(), 1);
    }

    void waitsUntilItIsReady() {
        Post post;
        bool ready = false;
        post.scene = [](int) { return QList<Element>{thing("text", "Done")}; };
        Lookout::Order order = forWords({"Done"});
        order.calm = true;
        order.most = 20;
        order.ready = [&ready] { return ready; };
        order.window = post.window(0);
        post.start(order);
        QTest::qWait(80);
        QVERIFY(post.found.isEmpty() && post.eyes.readNamesOf.isEmpty());
        // Also to say that it took too long.
        ready = true;
        QTRY_COMPARE(post.found.size(), 1);
        QCOMPARE(post.found[0].what, Lookout::Sight::TooLate);
        order.most = 10000;
        post.start(order);
        QTRY_COMPARE(post.found.size(), 2);
        QCOMPARE(post.found[1].what, Lookout::Sight::Word);
    }

    void theWindowCloses() {
        Post post;
        Lookout::Order order = forWords({"Done"});
        order.window = post.window(0);
        post.scene = [](int) { return QList<Element>{thing("text", "Busy")}; };
        post.start(order);
        QTRY_VERIFY(post.eyes.readNamesOf.size() > 1);
        // Out of the list isn't closed: it may be in a group.
        const QByteArray all = post.desktop.answers["j/clients"];
        post.desktop.answer("j/clients", "[]");
        post.desktop.tell("closewindow>>9");
        QTest::qWait(60);
        QVERIFY(post.found.isEmpty());
        post.desktop.answer("j/clients", all);
        const qsizetype before = post.eyes.readNamesOf.size();
        QTRY_VERIFY(post.eyes.readNamesOf.size() > before);
        QVERIFY(std::all_of(post.eyes.readNamesOf.begin(), post.eyes.readNamesOf.end(), [](const QString &address) { return address == "0x2"; }));
        post.desktop.tell("closewindow>>2");
        QTRY_COMPARE(post.found.size(), 1);
        QCOMPARE(post.found[0].what, Lookout::Sight::Closed);
    }

    void stoppedMeansSilent() {
        Post post;
        post.scene = [](int) { return QList<Element>{thing("text", "Done")}; };
        post.start(forWords({"Done"}));
        QTRY_COMPARE(post.eyes.readNamesOf.size(), 1);
        // The answer is under way.
        post.lookout.stop();
        QTest::qWait(60);
        QVERIFY(post.found.isEmpty());
        // Whoever hears of the one can start the next.
        int second = 0;
        post.lookout.start(forWords({"Done"}), [&](const Lookout::Sight &) {
            post.lookout.start(forWords({"Done"}), [&second](const Lookout::Sight &) { ++second; });
        });
        QTRY_COMPARE(second, 1);
    }

    // What comes at all moves something until then.
    void endsWhenNothingMoves_data() {
        QTest::addColumn<QString>("then");
        QTest::addColumn<int>("what");
        QTest::newRow("still") << "nothing" << int(Lookout::Sight::Still);
        QTest::newRow("something moves") << "moves" << int(Lookout::Sight::TooLate);
        QTest::newRow("it says that it loads") << "loads" << int(Lookout::Sight::TooLate);
        QTest::newRow("a bar that fills") << "bar" << int(Lookout::Sight::TooLate);
        QTest::newRow("it comes") << "comes" << int(Lookout::Sight::Word);
        QTest::newRow("nobody wants that") << "unwanted" << int(Lookout::Sight::TooLate);
    }
    void endsWhenNothingMoves() {
        QFETCH(QString, then);
        QFETCH(int, what);
        Post post;
        QElapsedTimer since;
        since.start();
        post.scene = [&](int reading) {
            QList<Element> all{thing("text", "Overview")};
            if (then == "moves")
                all << thing("text", QString("Row %1").arg(reading));
            else if (then == "loads")
                all << thing("text", "Loading the stock…");
            else if (then == "bar")
                all << thing("progress bar", "");
            else if (then == "comes" && since.elapsed() > 100)
                all << thing("text", "Total");
            return all;
        };
        Lookout::Order order = forWords({"Total"});
        order.most = 700;
        order.still = then == "unwanted" ? 0 : 250;
        post.start(order);
        QTRY_COMPARE(post.found.size(), 1);
        QCOMPARE(int(post.found[0].what), what);
        if (then == "nothing")
            QVERIFY(since.elapsed() >= 250 && since.elapsed() < 650);
    }

    void aClockIsNoNews() {
        Post post;
        post.scene = [](int reading) { return QList<Element>{thing("text", QString("12:00:%1").arg(reading)), thing("text", QString("Export %1% complete").arg(reading))}; };
        Lookout::Order order = forWords({"Export complete", "complete"});
        order.most = 200;
        post.start(order);
        QTRY_COMPARE(post.found.size(), 1);
        QCOMPARE(post.found[0].what, Lookout::Sight::TooLate);
        QVERIFY(!post.found[0].blind);
    }
};

QTEST_GUILESS_MAIN(LookoutTests)
#include "lookout_tests.moc"
