#include "codexengine.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

#include <signal.h>

namespace {

const Engine::Picture picture{"made-up", "image/png"};
const char *pictureUrl = "data:image/png;base64,bWFkZS11cA==";

QJsonArray tools(const QString &name = "act") {
    return {QJsonObject{{"name", name}, {"description", "Does it."}, {"parameters", QJsonObject{{"type", "object"}}}}};
}

bool alive(qint64 pid) {
    // Not a zombie either: those still answer to a signal.
    QFile status(QString("/proc/%1/stat").arg(pid));
    return status.open(QIODevice::ReadOnly) && !status.readAll().contains(") Z ");
}

} // namespace

class CodexEngineTests : public QObject {
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_directory;

    QString program() const { return m_directory->filePath("codex"); }

    void setMode(const QByteArray &mode) const {
        QFile file(m_directory->filePath("mode"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(mode);
    }

    QList<QJsonObject> log() const {
        QFile file(m_directory->filePath("log"));
        QList<QJsonObject> entries;
        if (file.open(QIODevice::ReadOnly))
            while (!file.atEnd())
                entries.append(QJsonDocument::fromJson(file.readLine()).object());
        return entries;
    }

    // Everything of one kind the fake was sent: the parameters of a method, or
    // the entries with this key.
    QList<QJsonValue> received(const QString &method) const {
        QList<QJsonValue> found;
        for (const QJsonObject &entry : log()) {
            if (entry["method"].toString() == method)
                found.append(entry["params"]);
            else if (entry.contains(method))
                found.append(entry);
        }
        return found;
    }
    QJsonValue answerTo(int id) const {
        for (const QJsonObject &entry : log())
            if (!entry.contains("method") && entry["id"].toInt() == id)
                return entry;
        return QJsonValue::Undefined;
    }

    // An engine, and all it said.
    struct Talk {
        explicit Talk(const QString &program, const QString &model = {}, bool fast = false)
            : engine({program, model, fast}), ready(&engine, &CodexEngine::ready), text(&engine, &Engine::textDelta),
              call(&engine, &Engine::toolCall), finished(&engine, &Engine::turnFinished),
              failed(&engine, &Engine::failed) {
            engine.setUp("Help with the desktop.", tools());
        }
        QString written() const {
            QString all;
            for (const QList<QVariant> &delta : text)
                all += delta[0].toString();
            return all;
        }
        Engine::Problem problem() const { return failed.last()[0].value<Engine::Problem>(); }
        QString message() const { return failed.last()[1].toString(); }

        CodexEngine engine;
        QSignalSpy ready, text, call, finished, failed;
    };

private slots:
    void init() {
        m_directory = std::make_unique<QTemporaryDir>();
        qputenv("XDG_RUNTIME_DIR", m_directory->path().toUtf8());
        QVERIFY(QFile::copy(SOURCE_DIRECTORY "/tests/fakecodex.py", program()));
        QVERIFY(QFile::setPermissions(program(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    }

    void answersWithAPictureAndKeepsTheConversation() {
        Talk talk(program(), "fake-1");
        talk.engine.warmUp();
        talk.engine.warmUp();
        QTRY_COMPARE(talk.ready.size(), 1);
        QVERIFY(!talk.engine.busy());

        talk.engine.send({"hello", {picture}});
        QVERIFY(talk.engine.busy());
        QTRY_COMPARE(talk.finished.size(), 1);
        QVERIFY(!talk.engine.busy());
        QCOMPARE(talk.finished[0][0].toString(), "Hello there.");
        QCOMPARE(talk.text.size(), 2);
        QCOMPARE(talk.written(), "Hello there.");

        // This time Codex names the turn before it answers.
        talk.engine.send({"early", {}});
        QTRY_COMPARE(talk.finished.size(), 2);
        QCOMPARE(talk.failed.size(), 0);

        QCOMPARE(received("started").size(), 1);
        QCOMPARE(received("thread/start").size(), 1);
        const QList<QJsonValue> turns = received("turn/start");
        QCOMPARE(turns.size(), 2);
        QCOMPARE(turns[0]["effort"].toString(), "low");
        QCOMPARE(turns[0]["input"],
                 (QJsonArray{QJsonObject{{"type", "text"}, {"text", "hello"}},
                             QJsonObject{{"type", "image"}, {"url", pictureUrl}}}));
        QCOMPARE(turns[1]["threadId"].toString(), "thread-1");
    }

    void asksForOmargosToolsAndNothingElse() {
        Talk talk(program(), "fake-1");
        talk.engine.warmUp();
        QTRY_COMPARE(talk.ready.size(), 1);

        const QJsonValue thread = received("thread/start").value(0);
        QCOMPARE(thread["isolatedDynamicTools"], true);
        QCOMPARE(thread["ephemeral"], true);
        QCOMPARE(thread["environments"], QJsonArray());
        QCOMPARE(thread["sandbox"], "read-only");
        QCOMPARE(thread["approvalPolicy"], "never");
        QCOMPARE(thread["model"], "fake-1");
        QCOMPARE(thread["serviceTier"], "default");
        QCOMPARE(thread["baseInstructions"], "Help with the desktop.");
        QCOMPARE(thread["config"]["features.shell_tool"], false);
        QCOMPARE(thread["config"]["web_search"], "disabled");
        QCOMPARE(thread["dynamicTools"],
                 (QJsonArray{QJsonObject{{"type", "function"}, {"name", "act"}, {"description", "Does it."},
                                         {"inputSchema", QJsonObject{{"type", "object"}}}}}));

        const QJsonValue start = received("started").value(0);
        QCOMPARE(start["arguments"].toArray().at(0), "app-server");
        QCOMPARE(start["files"], QJsonArray());
        QCOMPARE(start["deathSignal"].toInt(), SIGTERM);
        const QFileInfo directory(start["directory"].toString());
        QCOMPARE(directory.absolutePath(), QFileInfo(m_directory->path()).canonicalFilePath());
        QVERIFY(!(directory.permissions() & (QFile::ReadGroup | QFile::ReadOther | QFile::ExeOther)));
    }

    void sendsPicturesToOpenAiAndNowhereElse_data() {
        QTest::addColumn<QString>("address");
        QTest::newRow("openai_base_url") << "https://chatgpt.com/backend-api/codex";
        QTest::newRow("chatgpt_base_url") << "https://chatgpt.com/backend-api/";
    }
    void sendsPicturesToOpenAiAndNowhereElse() {
        QFETCH(QString, address);
        // Codex is set up to go through another server. That isn't where
        // Omargo says the screen goes.
        setMode(QTest::currentDataTag());
        Talk talk(program());
        talk.engine.send({"hello", {picture}});
        QTRY_COMPARE(talk.finished.size(), 1);
        QCOMPARE(received("started").size(), 2);
        QVERIFY(received("started")[1]["arguments"].toArray().contains(QString("%1=\"%2\"").arg(QTest::currentDataTag(), address)));
        QCOMPARE(received("thread/start").size(), 1);
        QCOMPARE(received("turn/start").size(), 1);
    }

    void refusesACodexThatKeepsItsOwnTools() {
        setMode("old");
        Talk talk(program());
        talk.engine.send({"hello", {}});
        QTRY_COMPARE(talk.failed.size(), 1);
        QCOMPARE(talk.problem(), Engine::Problem::NotSetUp);
        QCOMPARE(received("turn/start").size(), 0);
    }

    void passesOnAToolCallAndItsAnswer() {
        Talk talk(program());
        talk.engine.send({"tool", {}});
        QTRY_COMPARE(talk.call.size(), 1);
        QCOMPARE(talk.call[0][1].toString(), "act");
        QCOMPARE(talk.call[0][2].toJsonObject(), (QJsonObject{{"say", "Pressing Save"}, {"x", 3}}));
        QVERIFY(talk.engine.busy());

        talk.engine.answerTool("unknown", {"Nothing.", {}}, true);
        const QString id = talk.call[0][0].toString();
        talk.engine.answerTool(id, {"Pressed.", {picture}}, true);
        talk.engine.answerTool(id, {"Twice.", {}}, true);
        QTRY_COMPARE(talk.finished.size(), 1);
        QCOMPARE(talk.finished[0][0].toString(), "Saved.");
        QCOMPARE(answerTo(1)["result"]["success"], true);
        QCOMPARE(answerTo(1)["result"]["contentItems"],
                 (QJsonArray{QJsonObject{{"type", "inputText"}, {"text", "Pressed."}},
                             QJsonObject{{"type", "inputImage"}, {"imageUrl", pictureUrl}}}));
    }

    void takesTwoToolCallsInATurn() {
        Talk talk(program());
        talk.engine.send({"two", {}});
        QTRY_COMPARE(talk.call.size(), 1);
        talk.engine.answerTool(talk.call[0][0].toString(), {"First.", {}}, false);
        QTRY_COMPARE(talk.call.size(), 2);
        QVERIFY(talk.call[0][0] != talk.call[1][0]);
        talk.engine.answerTool(talk.call[1][0].toString(), {"Second.", {}}, true);
        QTRY_COMPARE(talk.finished.size(), 1);
        QCOMPARE(answerTo(1)["result"]["success"], false);
        QCOMPARE(answerTo(2)["result"]["success"], true);
        // What was said in between stays apart from the answer.
        QCOMPARE(talk.written(), "Looking.\n\nDone.");
        QCOMPARE(talk.finished[0][0].toString(), "Done.");
    }

    void writesAnAnswerThatComesInOnePiece() {
        Talk talk(program());
        talk.engine.send({"whole", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
        QCOMPARE(talk.written(), "In one piece.");
    }

    void steersARunningTurn() {
        Talk talk(program());
        talk.engine.send({"slow", {}});
        talk.engine.steer({"the blue one", {}}); // Before Codex has even started.
        QTRY_COMPARE(received("turn/start").size(), 1);
        QCOMPARE(received("turn/start")[0]["input"][0]["text"], "slow\n\nthe blue one");
        QTest::qWait(50);
        talk.engine.steer({"no, the red one", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
        QCOMPARE(talk.finished[0][0].toString(), "Noted.");
        const QJsonValue steered = received("turn/steer").value(0);
        QCOMPARE(steered["expectedTurnId"], "turn-1");
        QCOMPARE(steered["input"][0]["text"], "no, the red one");
    }

    void passesOnWhatWasSaid() {
        Talk talk(program());
        const QString url = "data:audio/wav;base64,UklGRg==";
        talk.engine.send({"slow", {{"jpeg", "image/jpeg"}}, {"RIFF"}});
        QTRY_COMPARE(received("turn/start").size(), 1);
        const QJsonValue input = received("turn/start")[0]["input"];
        QCOMPARE(input[0]["text"], "slow");
        QCOMPARE(input[1]["type"], "audio");
        QCOMPARE(input[1]["url"], url);
        QCOMPARE(input[2]["type"], "image");
        QTest::qWait(50);
        talk.engine.steer({"More", {}, {"RIFF"}});
        QTRY_COMPARE(talk.finished.size(), 1);
        const QJsonValue steered = received("turn/steer").value(0)["input"];
        QCOMPARE(steered[0]["text"], "More");
        QCOMPARE(steered[1]["url"], url);
    }

    void steersATurnThatHasNoNameYet() {
        Talk talk(program());
        talk.engine.warmUp();
        QTRY_COMPARE(talk.ready.size(), 1);
        talk.engine.send({"late", {}});
        talk.engine.steer({"and quickly", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
        QCOMPARE(received("turn/steer").value(0)["input"][0]["text"], "and quickly");
    }

    void keepsWhatCameTooLateForTheNextRequest() {
        Talk talk(program());
        talk.engine.send({"slow", {}});
        QTRY_COMPARE(received("turn/start").size(), 1);
        QTest::qWait(50);
        talk.engine.steer({"too late", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
        QTest::qWait(50);
        talk.engine.send({"hello", {}});
        QTRY_COMPARE(talk.finished.size(), 2);
        QCOMPARE(received("turn/start").value(1)["input"][0]["text"], "hello\n\ntoo late");
    }

    void interruptsAndGoesOn() {
        Talk talk(program());
        talk.engine.send({"tool", {}});
        QTRY_COMPARE(talk.call.size(), 1);
        talk.engine.interrupt();
        QVERIFY(!talk.engine.busy());
        talk.engine.answerTool(talk.call[0][0].toString(), {"Too late.", {}}, true);
        talk.engine.send({"hello", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
        QTest::qWait(50);
        // Nothing of what still came in for the first turn got through.
        QCOMPARE(talk.written(), "Hello there.");
        QCOMPARE(talk.call.size(), 1);
        QCOMPARE(talk.finished.size(), 1);
        QCOMPARE(talk.failed.size(), 0);
        QVERIFY(answerTo(1).isUndefined());
        QCOMPARE(answerTo(90)["result"]["success"], false);
        QCOMPARE(received("turn/interrupt").value(0)["turnId"], "turn-1");
        QCOMPARE(received("overlap").size(), 0);
        QCOMPARE(received("thread/start").size(), 1);
    }

    void interruptsATurnThatHasNoNameYet() {
        Talk talk(program());
        talk.engine.warmUp();
        QTRY_COMPARE(talk.ready.size(), 1);
        talk.engine.send({"late", {}});
        talk.engine.interrupt();
        talk.engine.send({"hello", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
        QCOMPARE(talk.written(), "Hello there.");
        QCOMPARE(received("turn/interrupt").value(0)["turnId"], "turn-1");
        QCOMPARE(received("overlap").size(), 0);
    }

    void leavesATurnThatWillNotEnd() {
        Talk talk(program());
        talk.engine.send({"deaf", {}});
        QTRY_COMPARE(received("turn/start").size(), 1);
        talk.engine.interrupt();
        talk.engine.send({"hello", {}});
        QTRY_COMPARE_WITH_TIMEOUT(talk.finished.size(), 1, 9000);
        QCOMPARE(received("thread/start").size(), 2);
        QCOMPARE(received("turn/start").value(1)["threadId"], "thread-2");
        QCOMPARE(talk.written(), "Hello there.");
    }

    void takesTheNextRequestWhileItSaysItIsDone() {
        Talk talk(program());
        QStringList answers;
        // Connected twice: the second hears it after the first has sent.
        connect(&talk.engine, &Engine::turnFinished, this, [&] {
            if (answers.size() < 2)
                talk.engine.send({"whole", {}});
        });
        connect(&talk.engine, &Engine::turnFinished, this, [&](const QString &text) { answers.append(text); });
        talk.engine.send({"hello", {}});
        QTRY_COMPARE(answers.size(), 3);
        QCOMPARE(answers, (QStringList{"Hello there.", "In one piece.", "In one piece."}));
        QCOMPARE(received("overlap").size(), 0);
    }

    void dropsARequestThatIsInterruptedBeforeCodexRuns() {
        Talk talk(program());
        talk.engine.send({"hello", {}});
        talk.engine.interrupt();
        QTRY_COMPARE(talk.ready.size(), 1);
        QTest::qWait(50);
        QCOMPARE(received("turn/start").size(), 0);
        QCOMPARE(talk.finished.size() + talk.failed.size(), 0);
    }

    void declinesEverythingThatIsNotOmargos() {
        Talk talk(program());
        talk.engine.send({"foreign", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
        QCOMPARE(talk.call.size(), 0);
        QCOMPARE(answerTo(1)["result"]["decision"], "decline");
        QCOMPARE(answerTo(2)["result"]["decision"], "decline");
        QCOMPARE(answerTo(3)["result"]["permissions"], QJsonObject());
        QCOMPARE(answerTo(4)["result"]["action"], "decline");
        QCOMPARE(answerTo(5)["result"]["decision"], "abort");
        QVERIFY(answerTo(6)["error"].isObject());
        QCOMPARE(answerTo(7)["result"]["success"], false);
    }

    void stopsACodexThatActsAlone() {
        Talk talk(program());
        talk.engine.send({"alone", {}});
        QTRY_COMPARE(talk.failed.size(), 1);
        QVERIFY(!talk.engine.busy());
        QTRY_COMPARE(received("turn/interrupt").size(), 1);
        talk.engine.send({"hello", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
        QCOMPARE(talk.written(), "Hello there.");
    }

    void failsWhenCodexCrashesInATurn() {
        Talk talk(program());
        talk.engine.send({"crash", {}});
        QTRY_COMPARE(talk.failed.size(), 1);
        QCOMPARE(talk.problem(), Engine::Problem::Failed);
        QVERIFY(!talk.engine.busy());
        talk.engine.send({"hello", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
        QCOMPARE(received("started").size(), 2);
    }

    void startsAgainOnceWhenCodexDiesInBetween() {
        Talk talk(program());
        const auto killLast = [this] { ::kill(received("started").last()["started"].toInteger(), SIGKILL); };
        talk.engine.warmUp();
        QTRY_COMPARE(talk.ready.size(), 1);
        killLast();
        QTRY_COMPARE(talk.ready.size(), 2);
        killLast();
        QTest::qWait(300);
        QCOMPARE(received("started").size(), 2);
        QCOMPARE(talk.failed.size(), 0);

        // The next request brings it back, and after that it may die again.
        talk.engine.send({"hello", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
        killLast();
        QTRY_COMPARE(talk.ready.size(), 4);
    }

    void saysWhenCodexDoesNotStart() {
        setMode("broken");
        Talk talk(program());
        talk.engine.send({"hello", {}});
        QTRY_COMPARE(talk.failed.size(), 1);
        QCOMPARE(talk.problem(), Engine::Problem::NotSetUp);
        QCOMPARE(received("started").size(), 2);
    }

    void saysWhenCodexIsMissing_data() {
        QTest::addColumn<bool>("launcher");
        QTest::newRow("no program") << false;
        QTest::newRow("a launcher without its program") << true;
    }
    void saysWhenCodexIsMissing() {
        QFETCH(bool, launcher);
        setMode("launcher");
        Talk talk(launcher ? program() : m_directory->filePath("nowhere"));
        talk.engine.send({"hello", {}});
        QTRY_COMPARE(talk.failed.size(), 1);
        QCOMPARE(talk.problem(), Engine::Problem::NotSetUp);
        QVERIFY(talk.message().contains("installed"));
    }

    void saysWhenNotSignedIn() {
        setMode("signedout");
        Talk talk(program());
        talk.engine.warmUp();
        QTRY_COMPARE(received("account/read").size(), 1);
        QTest::qWait(50);
        QCOMPARE(talk.failed.size(), 0); // Nobody asked for anything yet.
        talk.engine.send({"slow", {}});
        QTRY_COMPARE(talk.failed.size(), 1);
        QCOMPARE(talk.problem(), Engine::Problem::SignIn);

        setMode("");
        talk.engine.send({"hello", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
    }

    void explainsWhatWentWrong_data() {
        QTest::addColumn<int>("problem");
        const auto row = [](const char *word, Engine::Problem problem) { QTest::newRow(word) << int(problem); };
        row("limit", Engine::Problem::Limit);
        row("many", Engine::Problem::Limit);
        row("unauthorized", Engine::Problem::SignIn);
        row("model", Engine::Problem::Unsupported);
        row("nomodel", Engine::Problem::Unsupported);
        row("busy", Engine::Problem::Failed);
        row("policy", Engine::Problem::Refused);
        row("long", Engine::Problem::Failed);
        row("sound", Engine::Problem::Failed);
        row("cut", Engine::Problem::Unreachable);
        row("strange", Engine::Problem::Failed);
    }
    void explainsWhatWentWrong() {
        QFETCH(int, problem);
        Talk talk(program());
        talk.engine.send({QTest::currentDataTag(), {}});
        QTRY_COMPARE(talk.failed.size(), 1);
        QCOMPARE(int(talk.problem()), problem);
        QVERIFY(!talk.message().isEmpty());
        QVERIFY(!talk.message().contains("secret-detail"));
        QCOMPARE(talk.message().contains("Start over"), QStringList({"long", "sound"}).contains(QTest::currentDataTag()));
        QTest::qWait(30);
        QCOMPARE(talk.failed.size() + talk.finished.size(), 1);
        talk.engine.send({"hello", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
    }

    void saysWhenTheAllowanceComesBack() {
        Talk talk(program());
        const QDateTime resets = QDateTime::currentDateTime().addDays(2);
        talk.engine.send({QString("used %1").arg(resets.toSecsSinceEpoch()), {}});
        QTRY_COMPARE(talk.failed.size(), 1);
        QCOMPARE(talk.problem(), Engine::Problem::Limit);
        QVERIFY2(talk.message().contains(QLocale().toString(resets, QLocale::ShortFormat)), qPrintable(talk.message()));
    }

    void givesUpWithoutANetwork() {
        Talk talk(program());
        talk.engine.send({"hiccup", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
        talk.engine.send({"offline", {}});
        QTRY_COMPARE_WITH_TIMEOUT(talk.failed.size(), 1, 9000);
        QCOMPARE(talk.problem(), Engine::Problem::Unreachable);
        QTRY_COMPARE(received("turn/interrupt").size(), 1);
    }

    void startsOverOnTheSameProcess() {
        Talk talk(program());
        talk.engine.warmUp();
        QTRY_COMPARE(talk.ready.size(), 1);
        talk.engine.reset(); // Nothing to forget yet.
        talk.engine.send({"slow", {}});
        QTRY_COMPARE(received("turn/start").size(), 1);
        talk.engine.reset();
        QVERIFY(!talk.engine.busy());
        QTRY_COMPARE(talk.ready.size(), 2);
        talk.engine.send({"hello", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
        QCOMPARE(talk.written(), "Hello there.");
        QCOMPARE(received("started").size(), 1);
        QCOMPARE(received("thread/start").size(), 2);
        QCOMPARE(received("turn/start").value(1)["threadId"], "thread-2");
        QCOMPARE(received("thread/unsubscribe").value(0)["threadId"], "thread-1");
    }

    void startsOverWithOtherToolsOrInstructions() {
        Talk talk(program());
        talk.engine.warmUp();
        QTRY_COMPARE(talk.ready.size(), 1);
        talk.engine.setUp("Help with the desktop.", tools());
        talk.engine.setUp("Help with the desktop.", tools("point"));
        QTRY_COMPARE(talk.ready.size(), 2);
        QCOMPARE(received("thread/start").size(), 2);
        QCOMPARE(received("thread/start")[1]["dynamicTools"][0]["name"], "point");
        talk.engine.send({"tool", {}}); // It calls the tool that is gone.
        QTRY_COMPARE(talk.finished.size(), 1);
        QCOMPARE(talk.call.size(), 0);
    }

    void takesCodexAlong_data() {
        QTest::addColumn<QByteArray>("mode");
        QTest::newRow("in a turn") << QByteArray();
        QTest::newRow("when it won't listen") << QByteArray("stubborn");
    }
    void takesCodexAlong() {
        QFETCH(QByteArray, mode);
        setMode(mode);
        auto talk = std::make_unique<Talk>(program());
        talk->engine.send({"slow", {}});
        QTRY_COMPARE(received("turn/start").size(), 1);
        const qint64 pid = received("started")[0]["started"].toInteger();
        QVERIFY(alive(pid));
        QElapsedTimer timer;
        timer.start();
        talk.reset();
        QVERIFY2(timer.elapsed() < 50, "The window would freeze");
        QTRY_VERIFY_WITH_TIMEOUT(!alive(pid), 2000);
    }

    void tellsWhoIsSignedIn_data() {
        QTest::addColumn<QByteArray>("mode");
        QTest::addColumn<bool>("installed");
        QTest::addColumn<bool>("signedIn");
        QTest::addColumn<QString>("plan");
        QTest::newRow("a plan") << QByteArray() << true << true << "Plus";
        QTest::newRow("nobody") << QByteArray("signedout") << true << false << "";
        QTest::newRow("a key") << QByteArray("key") << true << false << "";
        QTest::newRow("broken") << QByteArray("broken") << true << false << "";
        QTest::newRow("missing") << QByteArray("launcher") << false << false << "";
    }
    void tellsWhoIsSignedIn() {
        QFETCH(QByteArray, mode);
        setMode(mode);
        int answers = 0;
        CodexEngine::account(program(), this, [&](bool installed, bool signedIn, const QString &plan) {
            ++answers;
            QTEST(installed, "installed");
            QTEST(signedIn, "signedIn");
            QTEST(plan, "plan");
        });
        QTRY_COMPARE(answers, 1);
        QTest::qWait(50);
        QCOMPARE(answers, 1);
        for (const QJsonValue &start : received("started"))
            QTRY_VERIFY(!alive(start["started"].toInteger()));
    }

    void saysNothingToWhoIsGone() {
        bool answered = false;
        auto context = std::make_unique<QObject>();
        CodexEngine::account(program(), context.get(), [&](bool, bool, const QString &) { answered = true; });
        context.reset();
        QTest::qWait(300);
        QVERIFY(!answered);
    }

    void listsTheModels() {
        QList<CodexEngine::Model> models;
        CodexEngine::models(program(), this, [&](const QList<CodexEngine::Model> &found) { models = found; });
        QTRY_COMPARE(models.size(), 2);
        QCOMPARE(models[0].id, "fake-1");
        QCOMPARE(models[0].name, "Fake 1");
        QCOMPARE(models[0].note, "Quick.");
        QVERIFY(models[0].pictures && models[0].isDefault);
        QVERIFY(!models[1].pictures && !models[1].isDefault);
        QVERIFY(models[0].fast && !models[1].fast);
        QVERIFY(models[0].hears && !models[1].hears);
    }

    void goesFastOnlyWhenAsked() {
        Talk talk(program(), "fake-1", true);
        talk.engine.warmUp();
        QTRY_COMPARE(talk.ready.size(), 1);
        QCOMPARE(received("thread/start").value(0)["serviceTier"], "priority");
        // A new conversation goes on the same way.
        talk.engine.send({"hello", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
        talk.engine.reset();
        QTRY_COMPARE(received("thread/start").size(), 2);
        QCOMPARE(received("thread/start").value(1)["serviceTier"], "priority");
    }
};

QTEST_GUILESS_MAIN(CodexEngineTests)
#include "codexengine_tests.moc"
