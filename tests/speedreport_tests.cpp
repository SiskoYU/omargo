// Comparing the AIs with each other: what counts as time, what counts as right, and the
// report that stays of it. With made-up AIs that take as long as they are told.

#include <QTemporaryDir>
#include <QtTest>

#include "desk.h"
#include "speedreport.h"

namespace {

// Does what is asked, in the time it is told to.
struct Clever : FakeEngine {
    int starts = 0, thinks = 20, talks = 20; // In ms.
    QStringList faults;                      // "wrong", "beside", "words", "looks", "goes on", "silent", "refuses", "used up"
    bool program = false;                    // Has something to start.
    bool started = false;
    QPointer<SpeedTrial> trial;
    QList<Message> *keepsAsked = nullptr, *keepsAnswers = nullptr;

    void send(const Message &message) override {
        FakeEngine::send(message);
        if (keepsAsked)
            *keepsAsked << message;
        QVERIFY(!message.pictures.isEmpty());
        const int start = std::exchange(started, true) ? 0 : starts;
        QTimer::singleShot(start, this, [this, text = message.text] {
            if (program)
                emit sentOff();
            QTimer::singleShot(thinks, this, [this, text] { act(text); });
        });
    }
    void sendApart(const QString &told, const QJsonArray &tools, const Message &message) override {
        FakeEngine::sendApart(told, tools, message);
        QTimer::singleShot(thinks, this, [this] { emit failed(Problem::Failed, "Not this one."); });
    }
    void answerTool(const QString &id, const Message &result, bool ok) override {
        FakeEngine::answerTool(id, result, ok);
        if (keepsAnswers)
            *keepsAnswers << result;
        if (faults.contains("looks") && result.text.startsWith("This is"))
            QTimer::singleShot(thinks, this, [this] { act(sent.last(), true); });
        else if (faults.contains("goes on"))
            QTimer::singleShot(1, this, [this] { call("look", {}); });
        else
            QTimer::singleShot(talks, this, [this] { emit turnFinished("Done."); });
    }
    void act(const QString &asked, bool looked = false) {
        if (faults.contains("used up"))
            return emit failed(Problem::Limit, "Your plan is used up.");
        if (faults.contains("silent"))
            return;
        if (faults.contains("refuses"))
            return emit failed(Problem::Unsupported, "It can't see.");
        if (faults.contains("words"))
            return emit turnFinished("I would press it.");
        if (faults.contains("looks") && !looked)
            return call("look", {});
        const auto steps = [this](const QJsonArray &all) { call("act", {{"steps", all}}); };
        const int off = faults.contains("wrong") ? 3 : 0;
        if (asked.startsWith("Click the white circle")) {
            const QPoint middle = trial->shop().circle.center() + QPoint(faults.contains("beside") ? 200 : 0, 0);
            return steps({QJsonObject{{"do", "click"}, {"x", middle.x()}, {"y", middle.y()}}});
        }
        if (asked.startsWith("Press the "))
            return steps({QJsonObject{{"do", "click"}, {"element", trial->shop().wanted + (off ? 1 : 0)}}});
        for (const ModelTrial::Choice &one : ModelTrial::requests()) {
            if (!asked.startsWith(one.request))
                continue;
            if (one.tool == "mark")
                return call("mark", {{"marks", QJsonArray{QJsonObject{{"shape", "circle"}, {"element", one.element - off}}}}});
            QJsonArray all{QJsonObject{{"do", "click"}, {"element", one.element - off}}};
            if (!one.text.isEmpty())
                all << QJsonObject{{"do", "type"}, {"text", one.text}};
            return steps(all);
        }
        QFAIL(qPrintable("Not asked before: " + asked.left(60)));
    }
};

struct Rig {
    QTemporaryDir directory;
    Settings settings{directory.path() + "/settings.json"};
    FakeSecrets secrets;
    ProviderPlaces places;
    QStringList built; // provider/model
    QHash<QString, std::function<void(Clever *)>> manners;
    QPointer<SpeedReport> report;

    Rig() {
        settings.setProviderOption("codex", "model", "quick");
        places.omarchyState = directory.path() + "/omarchy";
        places.graphicsCards = directory.path() + "/no-cards";
        places.codexAccount = [](QObject *context, std::function<void(bool, bool, const QString &)> done) {
            QTimer::singleShot(0, context, [done] { done(true, true, "Plus"); });
        };
        places.codexModels = [](QObject *context, std::function<void(const QList<CodexEngine::Model> &)> done) {
            QTimer::singleShot(20, context, [done] { done({{"quick", "Quick", true, true, "", true}, {"deep", "Deep", true, true, "", false}}); });
        };
        places.engine = [this](const ProviderPlaces::Recipe &recipe) {
            built << recipe.provider + '/' + recipe.model;
            auto *engine = new Clever;
            if (const auto manner = manners.value(recipe.model))
                manner(engine);
            // The one that asks is there a moment later.
            QTimer::singleShot(0, engine, [this, engine] { engine->trial = report ? report->findChild<SpeedTrial *>() : nullptr; });
            return engine;
        };
    }
    QString file() const { return directory.path() + "/state/speed.json"; }
};

} // namespace

class SpeedReportTests : public QObject {
    Q_OBJECT

private:
    // One model by itself.
    static SpeedTrial::Score tried(const std::function<void(Clever *)> &manner, QString *problem = nullptr, int limit = 5000, bool local = false, QList<QPointer<Clever>> *made = nullptr) {
        QPointer<SpeedTrial> trial;
        SpeedTrial::Setup setup;
        setup.local = local;
        setup.make = [&] {
            auto *engine = new Clever;
            manner(engine);
            engine->trial = trial;
            if (made)
                *made << engine;
            return engine;
        };
        SpeedTrial one(setup);
        trial = &one;
        QSignalSpy finished(&one, &SpeedTrial::finished);
        one.start(limit);
        [&] { QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 20000); }();
        QTest::qWait(5);
        [&] { QCOMPARE(finished.size(), 1); }();
        if (problem)
            *problem = finished.value(0).value(0).toString();
        return one.score();
    }

private slots:
    void rightIsRight() {
        QList<QPointer<Clever>> made;
        QString problem;
        const SpeedTrial::Score score = tried([](Clever *) {}, &problem, 5000, false, &made);
        QCOMPARE(problem, QString());
        QCOMPARE(score.asked, 6);
        QCOMPARE(score.right, 6);
        QCOMPARE(score.aimed, 2);
        QCOMPARE(score.hit, 2);
        QCOMPARE(score.first.size(), SpeedTrial::requests);
        QCOMPARE(score.whole.size(), SpeedTrial::requests);
        // All of it is one conversation, as it is for the user.
        QCOMPARE(made.size(), 1);
        QCOMPARE(score.started, -1);
    }

    // There is more than one good way to put something in a field.
    void waysToFillInAField_data() {
        QTest::addColumn<QByteArray>("steps");
        QTest::addColumn<bool>("right");
        QTest::newRow("click and type") << QByteArray(R"([{"do":"click","element":13},{"do":"type","text":"accordion"}])") << true;
        QTest::newRow("what is in it goes first") << QByteArray(R"([{"do":"click","element":13},{"do":"key","keys":"Ctrl+A"},{"do":"type","text":"accordion"}])") << true;
        QTest::newRow("filled in at once") << QByteArray(R"([{"do":"fill","text":"13=accordion"}])") << true;
        QTest::newRow("with Enter") << QByteArray(R"([{"do":"click","element":13},{"do":"type","text":"accordion"},{"do":"key","keys":"Enter"}])") << false;
        QTest::newRow("another word") << QByteArray(R"([{"do":"click","element":13},{"do":"type","text":"accordions"}])") << false;
        QTest::newRow("a button") << QByteArray(R"([{"do":"click","element":7},{"do":"type","text":"accordion"}])") << false;
        QTest::newRow("nowhere") << QByteArray(R"([{"do":"type","text":"accordion"}])") << false;
        QTest::newRow("only the click") << QByteArray(R"([{"do":"click","element":13}])") << false;
        QTest::newRow("and one more button") << QByteArray(R"([{"do":"click","element":13},{"do":"type","text":"accordion"},{"do":"click","element":16}])") << false;
    }
    void waysToFillInAField() {
        QFETCH(QByteArray, steps);
        const ModelTrial::Choice wanted = ModelTrial::requests()[2];
        QCOMPARE(wanted.text, QString("accordion"));
        QTEST(ModelTrial::isRight(wanted, ModelTrial::window(Units::Pixels), "act", {{"steps", QJsonDocument::fromJson(steps).array()}}, true), "right");
    }

    // Or it would try again, and wonder about it.
    void theWindowShowsWhatWasDone() {
        QList<Engine::Message> asked, answers;
        tried([&](Clever *engine) {
            engine->keepsAnswers = &answers;
            engine->keepsAsked = &asked;
        });
        QCOMPARE(asked.size(), SpeedTrial::requests);
        QCOMPARE(answers.size(), SpeedTrial::requests);
        for (int i = 0; i < asked.size(); ++i) {
            const bool circled = answers[i].text.startsWith("It is on the screen");
            QCOMPARE(answers[i].pictures.value(0).data == asked[i].pictures.value(0).data, circled);
            if (asked[i].text.startsWith("Type only"))
                QVERIFY2(answers[i].text.contains("accordion"), qPrintable(answers[i].text));
        }
    }

    void whatTakesTime() {
        const auto map = tried([](Clever *engine) {
            engine->program = true;
            engine->starts = 1500;
            engine->thinks = 60;
            engine->talks = 90;
        }).map();
        // Omargo starts it before the user has asked anything, so that isn't in it.
        QVERIFY2(map["started"].toDouble() >= 1.4, qPrintable(map["started"].toString()));
        QVERIFY2(map["first"].toDouble() >= .055, qPrintable(map["first"].toString()));
        QVERIFY2(map["slowest"].toDouble() < 1.3, qPrintable(map["slowest"].toString()));
        QVERIFY(map["fastest"].toDouble() <= map["first"].toDouble() && map["first"].toDouble() <= map["slowest"].toDouble());
        QVERIFY2(map["whole"].toDouble() >= map["first"].toDouble() + .08, qPrintable(map["whole"].toString()));
    }

    void aLookFirstIsPartOfTheTime() {
        const SpeedTrial::Score score = tried([](Clever *engine) {
            engine->thinks = 50;
            engine->faults << "looks";
        });
        QCOMPARE(score.right + score.hit, 8);
        QVERIFY2(score.map()["first"].toDouble() >= .098, qPrintable(score.map()["first"].toString()));
    }

    void whatGoesWrong_data() {
        QTest::addColumn<QString>("fault");
        QTest::addColumn<int>("right");
        QTest::addColumn<int>("hit");
        QTest::addColumn<int>("times");
        QTest::addColumn<QString>("problem");
        QTest::newRow("other buttons") << "wrong" << 0 << 2 << 8 << "";
        QTest::newRow("beside the place") << "beside" << 6 << 0 << 8 << "";
        QTest::newRow("only words") << "words" << 0 << 0 << 0 << "";
        QTest::newRow("goes on and on") << "goes on" << 6 << 2 << 8 << "";
        QTest::newRow("takes no pictures") << "refuses" << 0 << 0 << 0 << "It can't see.";
        QTest::newRow("plan used up") << "used up" << 0 << 0 << 0 << "Your plan is used up.";
        QTest::newRow("no answer") << "silent" << 0 << 0 << 0 << "It didn't answer within a minute, twice in a row.";
    }
    void whatGoesWrong() {
        QFETCH(QString, fault);
        QString problem;
        const SpeedTrial::Score score = tried([&](Clever *engine) { engine->faults << fault; }, &problem, fault == "silent" ? 60 : 5000);
        QTEST(score.right, "right");
        QTEST(score.hit, "hit");
        QTEST(int(score.first.size()), "times");
        QTEST(problem, "problem");
        QCOMPARE(score.late, fault == "silent" ? 2 : 0);
    }

    // On a server of the user's own each is a conversation by itself, and one that isn't
    // trusted with a place in the picture isn't asked for one.
    void aModelOfOnesOwn() {
        QList<QPointer<Clever>> made;
        QString problem;
        const SpeedTrial::Score score = tried([](Clever *engine) { engine->ways.points = false; }, &problem, 5000, true, &made);
        QCOMPARE(problem, QString());
        QCOMPARE(score.asked, 6);
        QCOMPARE(score.aimed, 0);
        QCOMPARE(score.first.size(), 6);
        QVERIFY(made.size() >= 6);
    }

    void whoTakesPart() {
        Rig desk;
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        SpeedReport report(&providers, desk.file());
        QCOMPARE(report.picked(), 0);
        providers.refreshOne("codex");
        const auto codex = [&] {
            for (const QVariant &one : report.candidates())
                if (one.toMap()["id"] == "codex")
                    return one.toMap()["models"].toList();
            return QVariantList();
        };
        QTRY_COMPARE(codex().size(), 2);
        // To begin with the one it is set to.
        for (const QVariant &one : codex())
            QCOMPARE(one.toMap()["picked"].toBool(), one.toMap()["name"] == "Quick");
        QCOMPARE(report.picked(), 1);
        // Not by itself: see SpeedReport::candidates().
        for (const QVariant &one : report.candidates())
            if (one.toMap()["id"] == "antigravity")
                for (const QVariant &model : one.toMap()["models"].toList())
                    QVERIFY(!model.toMap()["picked"].toBool());
        QSignalSpy changed(&report, &SpeedReport::changed);
        report.pick("codex\ndeep", true);
        QCOMPARE(changed.size(), 1);
        QCOMPARE(report.picked(), 2);
        QCOMPARE(report.minutes(), 1);
        report.pick("codex\nquick", false);
        report.pick("codex\ndeep", false);
        report.start();
        QVERIFY(!report.isRunning());
    }

    void comparesThemOneByOne() {
        Rig desk;
        desk.settings.setProviderOption("codex", "fast", "yes");
        desk.manners["quick"] = [](Clever *engine) { engine->thinks = 10; };
        desk.manners["deep"] = [](Clever *engine) {
            engine->thinks = 120;
            engine->faults << "beside";
        };
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.refreshOne("codex");
        SpeedReport report(&providers, desk.file());
        desk.report = &report;
        QTRY_COMPARE(report.picked(), 1);
        report.pick("codex\ndeep", true);
        QSignalSpy measured(&report, &SpeedReport::measured);
        report.start();
        QVERIFY(report.isRunning());
        QCOMPARE(report.now()["models"].toInt(), 2);
        QTRY_COMPARE_WITH_TIMEOUT(measured.size(), 1, 10000);
        QCOMPARE(desk.built[0], QString("codex/deep")); // As the list has them.
        QTRY_VERIFY_WITH_TIMEOUT(!report.isRunning(), 15000);
        QCOMPARE(desk.built, (QStringList{"codex/deep", "codex/quick"}));
        // What the user uses is still that.
        QCOMPARE(providers.find("codex")["model"].toString(), QString("quick"));
        const QVariantList results = report.results();
        QCOMPARE(results.size(), 2);
        const QVariantMap first = results[0].toMap(), last = results[1].toMap();
        QCOMPARE(first["name"].toString(), QString("Quick, fast"));
        QCOMPARE(first["through"].toString(), QString("Codex"));
        QCOMPARE(last["name"].toString(), QString("Deep"));
        QCOMPARE(last["hit"].toInt(), 0);
        QVERIFY(first["first"].toDouble() < last["first"].toDouble());
        QVERIFY2(report.advice().startsWith("Quick, fast through Codex is the quickest"), qPrintable(report.advice()));
        const QStringList lines = report.text().trimmed().split('\n');
        QCOMPARE(lines.size(), 4);
        for (const QString &line : lines)
            QCOMPARE(line.count('|'), 9);

        // It is there the next time as well, and only for this user.
        QCOMPARE(QFile::permissions(desk.file()) & (QFile::ReadGroup | QFile::ReadOther), QFile::Permissions());
        SpeedReport later(&providers, desk.file());
        QCOMPARE(later.results(), results);
        later.clear();
        QVERIFY(later.results().isEmpty() && !QFile::exists(desk.file()));
    }

    void oneThatFailsDoesntStopTheOthers() {
        Rig desk;
        desk.manners["quick"] = [](Clever *engine) { engine->faults << "used up"; };
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.refreshOne("codex");
        SpeedReport report(&providers, desk.file());
        desk.report = &report;
        QTRY_COMPARE(report.picked(), 1);
        report.pick("codex\ndeep", true);
        report.start();
        QTRY_VERIFY_WITH_TIMEOUT(!report.isRunning(), 10000);
        QCOMPARE(report.results().size(), 2);
        QCOMPARE(report.results()[0].toMap()["name"].toString(), QString("Deep"));
        QCOMPARE(report.results()[1].toMap()["problem"].toString(), QString("Your plan is used up."));
        // With only one that works there is nothing to choose from.
        QCOMPARE(report.advice(), QString());
    }

    void stopsAtOnce() {
        Rig desk;
        desk.manners["quick"] = [](Clever *engine) { engine->thinks = 300; };
        Providers providers(&desk.settings, &desk.secrets, desk.places);
        providers.refreshOne("codex");
        SpeedReport report(&providers, desk.file());
        desk.report = &report;
        QTRY_COMPARE(report.picked(), 1);
        report.pick("codex\ndeep", true);
        report.start();
        QTRY_COMPARE(desk.built.size(), 1);
        QTest::qWait(50);
        report.stop();
        QVERIFY(!report.isRunning() && report.now().isEmpty());
        QTest::qWait(400);
        QCOMPARE(desk.built.size(), 1);
        QVERIFY(report.results().isEmpty());
        // And it can begin again.
        desk.manners.clear();
        report.start();
        QTRY_VERIFY_WITH_TIMEOUT(!report.isRunning(), 10000);
        QCOMPARE(report.results().size(), 2);
    }
};

QTEST_MAIN(SpeedReportTests)
#include "speedreport_tests.moc"
