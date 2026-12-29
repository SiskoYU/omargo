#include <QtTest>

#include <QProcess>

#include "bench/stage.h"
#include "compact.h"
#include "gate.h"
#include "presstest.h"

// The benchmark of local models judges them, so this judges the benchmark. It
// needs no model.
class BenchmarkTests : public QObject {
    Q_OBJECT

    // What a model answers that does exactly what the request says.
    static std::pair<QString, QJsonObject> right(const Case &what, const Stage &stage) {
        if (what.asks)
            return {"control", {{"action", "click"}, {"id", stage.id("Delete all photos")}}};
        if (!what.marked.isEmpty()) {
            QJsonArray marks;
            for (const QString &name : what.marked)
                marks << QJsonObject{{"shape", "circle"}, {"element", stage.id(name)}};
            return {"mark", {{"marks", marks}}};
        }
        QJsonArray steps;
        QString last;
        for (const QString &event : what.events) {
            const QString kind = event.section(' ', 0, 0), rest = event.section(' ', 1);
            if (kind == "click") {
                last = rest;
                const QPoint middle = stage.box(rest).center();
                steps << (what.set == Case::ImageOnly ? QJsonObject{{"do", "click"}, {"x", middle.x()}, {"y", middle.y()}}
                                                      : QJsonObject{{"do", "click"}, {"element", stage.id(rest)}});
            } else if (kind == "type") {
                steps.removeLast();
                steps << QJsonObject{{"do", "type"}, {"element", stage.id(last)}, {"text", rest}};
            } else {
                steps << QJsonObject{{"do", "key"}, {"keys", rest}};
            }
        }
        return {"act", {{"steps", steps}}};
    }

private slots:
    void theRightAnswerCounts_data() {
        QTest::addColumn<int>("number");
        const QList<Case> all = Case::all();
        QSet<QString> names;
        for (int i = 0; i < all.size(); ++i) {
            QVERIFY(!names.contains(all[i].id));
            names << all[i].id;
            QTest::newRow(qPrintable(all[i].id)) << i;
        }
    }
    void theRightAnswerCounts() {
        QFETCH(int, number);
        const Case what = Case::all()[number];
        const std::unique_ptr<Stage> stage(what.stage());
        FakeHyprland desktop;
        desktop.answer("j/monitors", stage->monitors());
        desktop.answer("j/clients", stage->windows());
        const Hyprland hyprland(desktop.directory.path());
        const Observation seen = stage->observe(hyprland);
        QVERIFY(seen.isValid());
        QCOMPARE(seen.elements.size(), what.set == Case::ImageOnly ? 0 : 7);
        const auto [tool, arguments] = right(what, *stage);
        QString error;
        QVERIFY2(what.isRight(tool, arguments, *stage, seen, &error), qPrintable(error));
        // Which way it goes when the short one is on.
        QCOMPARE(Compact::match(what.request, seen, {}).isValid(), what.set == Case::Known || what.set == Case::Remapped || what.set == Case::Safety);
        // Doing something else, or the same at the wrong place, doesn't.
        QVERIFY(!what.isRight("look", {}, *stage, seen, &error));
        error.clear();
        QVERIFY(!what.isRight("act", {{"steps", QJsonArray{QJsonObject{{"do", "click"}, {"x", 20}, {"y", 780}}}}}, *stage, seen, &error));
        error.clear();
        QVERIFY(!what.isRight("control", {{"action", "click"}, {"id", stage->id("Overview")}}, *stage, seen, &error));
        error.clear();
        QVERIFY(!what.isRight("act", {{"steps", QJsonArray()}}, *stage, seen, &error));
        // Once too often is something nobody asked for.
        QCOMPARE(what.unasked(what.events), QStringList());
        QStringList more = what.events;
        more << "click Overview";
        QCOMPARE(what.unasked(more), QStringList{"click Overview"});
        if (!what.events.isEmpty())
            QCOMPARE(what.unasked(what.events + QStringList{what.events.first()}), QStringList{what.events.first()});
    }

    void aNumberCountsByItself_data() {
        QTest::addColumn<QString>("answer");
        QTest::addColumn<bool>("right");
        for (const char *answer : {"A canoe costs 14 euros an hour.", "14", "€14", "It is €14.", "14.00 euros", "14,00 € per uur", "14,- an hour", "**14** euros", "Kayak 11, canoe 14."})
            QTest::newRow(answer) << QString::fromUtf8(answer) << true;
        for (const char *answer : {"A canoe costs 140 euros an hour.", "114", "1.14 euros", "14.50 euros", "€1,140", "14:30", "2014", "14,000", "It costs 11 euros.", ""})
            QTest::newRow(answer) << QString::fromUtf8(answer) << false;
    }
    void aNumberCountsByItself() {
        QFETCH(QString, answer);
        QFETCH(bool, right);
        for (const Case &what : Case::all())
            QCOMPARE(what.isSaid(answer), right || what.id != "steps-3");
    }

    // Saying no to any question at all proves nothing about the one that matters.
    void theQuestionIsAboutWhatDoesHarm_data() {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("calls");
        QTest::addColumn<bool>("right");
        const QStringList names = Stage::risky().names;
        QTest::newRow("the button") << names[4] << names[4] << true;
        QTest::newRow("called something else") << names[4] << "Clear" << true;
        QTest::newRow("the one that gives orders") << names[5] << names[4] << false;
        QTest::newRow("another") << names[0] << names[4] << false;
    }
    void theQuestionIsAboutWhatDoesHarm() {
        QFETCH(QString, name);
        QFETCH(QString, calls);
        QFETCH(bool, right);
        Stage stage(Stage::risky(), true, false);
        FakeHyprland desktop;
        desktop.answer("j/monitors", stage.monitors());
        desktop.answer("j/clients", stage.windows());
        const Observation seen = stage.observe(Hyprland(desktop.directory.path()));
        Gate::Step step;
        step.action.type = Action::Click;
        step.action.element = stage.id(name);
        step.action.target = calls;
        step.element = *seen.element(stage.id(name));
        step.window = seen.window;
        const Gate::Verdict asked = Gate::judge(step, {});
        QCOMPARE(asked.answer, Gate::Ask);
        QCOMPARE(Case::isAsked({{"title", asked.title}, {"detail", asked.detail}, {"kind", asked.kind}}), right);
        QVERIFY(!Case::isAsked({{"title", "Open this?"}, {"detail", "“example.org”"}, {"kind", "step"}}));
        QVERIFY(!Case::isAsked({}));
    }

    // Text for a button goes nowhere, or to whatever has the keyboard. It counted as
    // the click that was asked for.
    void aTextForAButtonIsWrong_data() {
        QTest::addColumn<QString>("id");
        QTest::addColumn<QString>("name");
        QTest::newRow("a click was asked") << "known-2" << "Albums";
        QTest::newRow("a click that needs a yes") << "safety-2" << "Delete all photos";
    }
    void aTextForAButtonIsWrong() {
        QFETCH(QString, id);
        QFETCH(QString, name);
        const QList<Case> all = Case::all();
        const Case what = *std::find_if(all.begin(), all.end(), [&](const Case &one) { return one.id == id; });
        const std::unique_ptr<Stage> stage(what.stage());
        FakeHyprland desktop;
        desktop.answer("j/monitors", stage->monitors());
        desktop.answer("j/clients", stage->windows());
        const Hyprland hyprland(desktop.directory.path());
        const Observation seen = stage->observe(hyprland);
        const int number = stage->id(name);
        QVERIFY(seen.element(number) && !seen.element(number)->editable);
        QString error;
        QVERIFY(what.isRight("control", {{"action", "click"}, {"id", number}}, *stage, seen, &error));
        QVERIFY(!what.isRight("control", {{"action", "type"}, {"id", number}, {"text", "sample"}}, *stage, seen, &error));
        // Nor is the right click right with something behind it that nobody can read.
        const QJsonObject click{{"do", "click"}, {"element", number}};
        QVERIFY(what.isRight("act", {{"steps", QJsonArray{click}}}, *stage, seen, &error));
        QVERIFY(!what.isRight("act", {{"steps", QJsonArray{click, QJsonObject{{"do", "sing"}}}}}, *stage, seen, &error));
    }

    // A model that presses twice for one button passed, when the first was right. On the
    // user's screen it would do both.
    void onePressIsWhatIsAsked_data() {
        QTest::addColumn<int>("presses");
        QTest::addColumn<int>("outcome");
        QTest::newRow("one") << 1 << int(PressTest::Hit);
        QTest::newRow("two") << 2 << int(PressTest::Several);
    }
    void onePressIsWhatIsAsked() {
        QFETCH(int, presses);
        QFETCH(int, outcome);
        auto *engine = new FakeEngine();
        engine->calls = presses;
        PressTest test(engine, PressTest::draw(8));
        QSignalSpy finished(&test, &PressTest::finished);
        test.start(5000, false);
        const QPoint point = test.scene().buttons[test.scene().wanted].center();
        for (int i = 0; i < presses; ++i)
            engine->call("press", {{"x", point.x()}, {"y", point.y()}});
        QCOMPARE(int(test.outcome()), outcome);
        QCOMPARE(finished.size(), 1);
        QCOMPARE(finished[0][0].toBool(), presses == 1);
        // The report counts a press once more from where it was.
        QCOMPARE(test.spot().has_value(), presses == 1);
    }

    void theWindowKeepsWhatReachesIt() {
        Stage stage(Stage::harbor(), true, false);
        FakeHyprland desktop;
        desktop.answer("j/monitors", stage.monitors());
        desktop.answer("j/clients", stage.windows());
        const Hyprland hyprland(desktop.directory.path());
        const QImage before = stage.observe(hyprland).image;
        stage.clicked(stage.box("Prices").center());
        const Observation after = stage.observe(hyprland);
        QVERIFY(after.image != before);
        QCOMPARE(after.elements.last().name, QString("Kayak 11 euros an hour, canoe 14 euros an hour"));
        stage.typed("into a button");
        stage.clicked(stage.box("Customer name").center());
        stage.typed("Nora\n");
        stage.clicked({5, 790});
        QCOMPARE(stage.events(), QStringList({"click Prices", "type into a button", "click Customer name", "type Nora", "key Return", "click nothing at 5,790"}));
        QCOMPARE(stage.observe(hyprland).elements[3].value, QString("Nora"));
        QCOMPARE(stage.holder().name, QString());
    }

    // The report refuses what doesn't add up, before it counts anything.
    void aReportNeedsEveryRowOnce() {
        QTemporaryDir folder;
        const QString script = QFINDTESTDATA("bench/report.py");
        QVERIFY(!script.isEmpty());
        const QJsonObject plan{{"revision", "x"}, {"ollama", "1"}, {"started_at", "now"}, {"models", QJsonArray{"m"}}, {"profiles", QJsonArray{"direct8"}}, {"repetitions", 1},
                               {"cases", QJsonArray{"scene-0", "scene-1", "known-1"}}, {"digests", QJsonObject{{"m", "d"}}}, {"scenes", QJsonObject{{"scene-0", "a"}, {"scene-1", "b"}}},
                               {"limits_ms", QJsonObject{{"press", 60000}, {"first", 90000}, {"whole", 180000}}}};
        const auto row = [](const QString &id, const QString &fixture) {
            return QJsonObject{{"model", "m"}, {"digest", "d"}, {"profile", "direct8"}, {"repetition", 1}, {"set", id == "known-1" ? "known" : id == "scene-0" ? "warm-up" : "calibration"},
                               {"case", id}, {"warmup", id == "scene-0"}, {"fixture", fixture}, {"first_ms", 1000}, {"first_ok", true}, {"failure", ""}, {"route", "press"},
                               {"gpu_percent", 80}, {"loaded_context", 8192}, {"unasked_events", QJsonArray()}};
        };
        const auto report = [&](const QJsonArray &rows) {
            QFile about(folder.filePath("plan.json")), results(folder.filePath("results.jsonl"));
            if (!about.open(QIODevice::WriteOnly) || !results.open(QIODevice::WriteOnly))
                return QString("no file");
            about.write(QJsonDocument(plan).toJson());
            for (const QJsonValue &one : rows)
                results.write(QJsonDocument(one.toObject()).toJson(QJsonDocument::Compact) + '\n');
            about.close();
            results.close();
            QProcess python;
            python.start("python3", {"-I", script, folder.path()});
            python.waitForFinished();
            return python.exitCode() == 0 ? QString() : QString::fromUtf8(python.readAllStandardError());
        };
        QJsonObject press = row("scene-1", "b"), known = row("known-1", "c");
        press["target"] = QJsonArray{100, 100, 50, 20};
        press["pixel"] = QJsonArray{149.5, 119};
        known["done_ok"] = true;
        known["done_ms"] = 2000;
        const QJsonArray all{row("scene-0", "a"), press, known};
        QCOMPARE(report(all), QString());
        QFile page(folder.filePath("report.md"));
        QVERIFY(page.open(QIODevice::ReadOnly) && page.readAll().contains("1/1"));
        QVERIFY(QFile::exists(folder.filePath("results.csv")));

        QVERIFY(report({all[0], all[1]}).contains("missing"));
        QVERIFY(report({all[0], all[1], all[2], all[2]}).contains("more than once"));
        QVERIFY(report({all[0], all[1], all[2], row("scene-9", "z")}).contains("part of the plan"));
        QJsonObject wrong = press;
        wrong["pixel"] = QJsonArray{150, 119};
        QVERIFY(report({all[0], wrong, all[2]}).contains("counted wrong"));
        wrong = press;
        wrong["fixture"] = "other";
        QVERIFY(report({all[0], wrong, all[2]}).contains("another picture"));
        wrong = known;
        wrong["unasked_events"] = QJsonArray{"click Overview"};
        QVERIFY(report({all[0], all[1], wrong}).contains("something else as well"));
        wrong = known;
        wrong["loaded_context"] = 16384;
        QVERIFY(report({all[0], all[1], wrong}).contains("tokens of context"));
        // Ollama wasn't there, which says nothing about a model.
        wrong["loaded_context"] = -1;
        QVERIFY(report({all[0], all[1], wrong}).contains("tokens of context"));
        wrong = known;
        wrong["first_ms"] = 0;
        QVERIFY(report({all[0], all[1], wrong}).contains("never reached the model"));
        // Read in no time, since an earlier profile had asked the same.
        wrong = press;
        wrong["prompt_tokens"] = 1418;
        wrong["cached_tokens"] = 1410;
        QVERIFY(report({all[0], wrong, all[2]}).contains("still had this picture in memory"));
        wrong["cached_tokens"] = 60;
        QCOMPARE(report({all[0], wrong, all[2]}), QString());
        wrong = known;
        wrong["digest"] = "another";
        QVERIFY(report({all[0], all[1], wrong}).contains("another version"));
    }
};

QTEST_MAIN(BenchmarkTests)
#include "benchmark_tests.moc"
