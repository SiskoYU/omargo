#include "acpengine.h"
#include "claudeengine.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QTemporaryDir>
#include <QtTest>

#include <signal.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

const Engine::Picture picture{"made-up", "image/png"};
const char *pictureData = "bWFkZS11cA==";
const QStringList kinds{"claude", "agy", "grok"};

QJsonArray tools(const QString &name = "act") {
    return {QJsonObject{{"name", name}, {"description", "Does it."},
                        {"parameters", QJsonObject{{"type", "object"}, {"properties", QJsonObject{{"x", QJsonObject{{"type", "number"}}}}}}}}};
}

bool alive(qint64 pid) {
    // Not a zombie either: those still answer to a signal.
    QFile status(QString("/proc/%1/stat").arg(pid));
    return status.open(QIODevice::ReadOnly) && !status.readAll().contains(") Z ");
}

QString textOf(const QJsonValue &value) { return QString::fromUtf8(QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact)); }

} // namespace

class ProgramEngineTests : public QObject {
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_directory;

    QString program(const QString &kind) const { return m_directory->filePath(kind); }
    static QString bridge() { return QCoreApplication::applicationDirPath() + "/omargo"; }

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
    // Everything of one kind it noted: the parameters of a method, or what goes with a key.
    QList<QJsonValue> noted(const QString &what) const {
        QList<QJsonValue> found;
        for (const QJsonObject &entry : log()) {
            if (entry["method"].toString() == what)
                found.append(entry["params"]);
            else if (entry.contains(what))
                found.append(entry[what]);
        }
        return found;
    }
    // The requests that Omargo handed over, each as what the AI gets of it.
    QList<QJsonArray> requests() const {
        QList<QJsonArray> found;
        for (const QJsonObject &entry : log()) {
            if (entry["type"] == "user")
                found.append(entry["message"]["content"].toArray());
            else if (entry["method"] == "session/prompt" && !entry["params"]["prompt"][0]["text"].toString().startsWith("(Omargo opens"))
                found.append(entry["params"]["prompt"].toArray());
        }
        return found;
    }
    QStringList folders() const {
        return QDir(m_directory->filePath("cache/omargo/programs")).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    }

    // A folder as an Omargo makes it, with something that its program keeps elsewhere.
    void leave(const QString &name, const QByteArray &owner, const QByteArray &program = {}, const QStringList &also = {}) const {
        const QString folder = m_directory->filePath("cache/omargo/programs/" + name), kept = m_directory->filePath("kept/" + name);
        QVERIFY(QDir().mkpath(folder) && QDir().mkpath(kept));
        const QJsonObject traces{{"paths", QJsonArray::fromStringList(QStringList(kept) + also)}, {"command", QJsonArray{this->program("agy"), "conversations", "clean", name}}};
        for (const auto &[file, text] : {std::pair<QString, QByteArray>{"owner", owner}, {"program", program}, {"traces.json", QJsonDocument(traces).toJson()}}) {
            QFile written(folder + '/' + file);
            QVERIFY(written.open(QIODevice::WriteOnly));
            written.write(text);
        }
    }
    bool isLeft(const QString &name) const {
        const bool folder = folders().contains(name), kept = QFileInfo::exists(m_directory->filePath("kept/" + name));
        return folder || kept;
    }

public:
    static ProgramEngine *make(const QString &kind, const ProgramEngine::Options &options) {
        if (kind == "claude")
            return new ClaudeEngine(options);
        return kind == "agy" ? static_cast<ProgramEngine *>(new AntigravityEngine(options)) : new GrokEngine(options);
    }
private:
    static QString nameOf(const QString &kind) { return kind == "claude" ? "Claude Code" : kind == "agy" ? "Antigravity" : "Grok"; }

    // An engine, and all it said.
    struct Talk {
        explicit Talk(const QString &kind, ProgramEngine::Options options)
            : engine(make(kind, options)), ready(engine.get(), &ProgramEngine::ready), text(engine.get(), &Engine::textDelta),
              call(engine.get(), &Engine::toolCall), caughtUp(engine.get(), &Engine::caughtUp), finished(engine.get(), &Engine::turnFinished),
              failed(engine.get(), &Engine::failed) {
            engine->setUp("Help with the desktop.", tools());
        }
        QString written() const {
            QString all;
            for (const QList<QVariant> &delta : text)
                all += delta[0].toString();
            return all;
        }
        QString callId(int which) const { return call[which][0].toString(); }
        Engine::Problem problem() const { return failed.last()[0].value<Engine::Problem>(); }
        QString message() const { return failed.last()[1].toString(); }

        std::unique_ptr<ProgramEngine> engine;
        QSignalSpy ready, text, call, caughtUp, finished, failed;
    };
    ProgramEngine::Options options(const QString &kind, const QString &model = {}) const { return {program(kind), model, bridge()}; }

    static void addKinds() {
        QTest::addColumn<QString>("kind");
        for (const QString &kind : kinds)
            QTest::newRow(qPrintable(kind)) << kind;
    }

private slots:
    void init() {
        m_directory = std::make_unique<QTemporaryDir>();
        qputenv("XDG_RUNTIME_DIR", m_directory->path().toUtf8());
        qputenv("XDG_CACHE_HOME", m_directory->filePath("cache").toUtf8());
        qputenv("GROK_HOME", m_directory->filePath("grokhome").toUtf8());
        qputenv("CLAUDE_CONFIG_DIR", m_directory->filePath("claudehome").toUtf8());
        for (const QString &kind : kinds) {
            QVERIFY(QFile::copy(SOURCE_DIRECTORY "/tests/fakeprogram.py", program(kind)));
            QVERIFY(QFile::setPermissions(program(kind), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        }
    }

    void answersWithAPictureAndKeepsTheConversation_data() { addKinds(); }
    void answersWithAPictureAndKeepsTheConversation() {
        QFETCH(QString, kind);
        Talk talk(kind, options(kind));
        talk.engine->warmUp();
        talk.engine->warmUp();
        QTRY_COMPARE(talk.ready.size(), 1);
        QVERIFY(!talk.engine->busy());
        QCOMPARE(requests().size(), 0);

        talk.engine->send({"hello", {picture}});
        QVERIFY(talk.engine->busy());
        QTRY_COMPARE(talk.finished.size(), 1);
        QVERIFY(!talk.engine->busy());
        QCOMPARE(talk.finished[0][0].toString(), "Hello there.");
        QCOMPARE(talk.text.size(), 2);
        QCOMPARE(talk.written(), "Hello there.");

        talk.engine->send({"hello again", {}});
        QTRY_COMPARE(talk.finished.size(), 2);
        QCOMPARE(talk.failed.size(), 0);
        QCOMPARE(noted("started").size(), 1);
        QCOMPARE(requests().size(), 2);
        const QString sent = textOf(requests()[0]);
        QVERIFY2(sent.contains(pictureData) && sent.contains("image/png") && sent.contains("hello"), qPrintable(sent));
        QVERIFY(!textOf(requests()[1]).contains("stopped"));
    }

    // In a folder of its own with nothing of the user in it, and with nothing in its surroundings
    // that sends the pictures of the screen somewhere else, or has them paid for by use.
    void sendsNothingElsewhere_data() { addKinds(); }
    void sendsNothingElsewhere() {
        QFETCH(QString, kind);
        const QList<QByteArray> names{"ANTHROPIC_BASE_URL", "ANTHROPIC_API_KEY", "CLAUDE_CODE_USE_BEDROCK", "GEMINI_API_KEY", "GOOGLE_API_KEY",
                                      "XAI_API_KEY", "GROK_CLI_CHAT_PROXY_BASE_URL"};
        for (const QByteArray &name : names)
            qputenv(name, "elsewhere");
        qputenv("OMARGO_TEST", "kept");
        Talk talk(kind, options(kind));
        talk.engine->warmUp();
        for (const QByteArray &name : names)
            qunsetenv(name);
        qunsetenv("OMARGO_TEST");
        QTRY_COMPARE(talk.ready.size(), 1);
        const QString environment = textOf(noted("environment")[0]);
        const auto passed = [&](const QString &name) { return environment.contains('"' + name + '"'); };
        const QHash<QString, QStringList> its{{"claude", {"ANTHROPIC_BASE_URL", "ANTHROPIC_API_KEY", "CLAUDE_CODE_USE_BEDROCK"}},
                                              {"agy", {"GEMINI_API_KEY", "GOOGLE_API_KEY"}},
                                              {"grok", {"XAI_API_KEY", "GROK_CLI_CHAT_PROXY_BASE_URL"}}};
        for (const QString &name : its[kind])
            QVERIFY2(!passed(name), qPrintable(name));
        QVERIFY(passed("OMARGO_TEST"));
        // Where they keep the sign-in stays as it is.
        QVERIFY(passed("GROK_HOME") && passed("CLAUDE_CONFIG_DIR"));

        const QString folder = noted("directory")[0].toString();
        QCOMPARE(QFileInfo(folder).dir().path(), m_directory->filePath("cache/omargo/programs"));
        QCOMPARE(QFile::permissions(folder) & (QFile::ReadGroup | QFile::ExeGroup | QFile::ReadOther | QFile::ExeOther), QFile::Permissions());
    }

    void givesOmargosToolsAndNothingElse_data() { addKinds(); }
    void givesOmargosToolsAndNothingElse() {
        QFETCH(QString, kind);
        Talk talk(kind, options(kind, "small"));
        talk.engine->warmUp();
        QTRY_COMPARE(talk.ready.size(), 1);
        QTRY_COMPARE(noted("tools").size(), 1);
        const QJsonArray given = noted("tools")[0].toArray();
        QCOMPARE(given.size(), 1);
        QCOMPARE(given[0]["name"].toString(), "act");
        QCOMPARE(given[0]["inputSchema"].toObject(), tools().first().toObject()["parameters"].toObject());
        QCOMPARE(noted("unknown")[0].toInt(), -32601);

        const QStringList arguments = noted("arguments")[0].toVariant().toStringList();
        const auto after = [&](const QString &name) { return arguments.contains(name) ? arguments.value(arguments.indexOf(name) + 1) : QString("not there"); };
        if (kind == "claude") {
            QCOMPARE(after("--tools"), "");
            QCOMPARE(after("--setting-sources"), "");
            QCOMPARE(after("--allowedTools"), "mcp__omargo");
            QCOMPARE(after("--effort"), "low");
            QCOMPARE(after("--model"), "small");
            for (const char *flag : {"--strict-mcp-config", "--no-session-persistence", "--disable-slash-commands", "--no-chrome"})
                QVERIFY2(arguments.contains(flag), flag);
            // Everybody on this PC can read what a program is started with.
            QVERIFY(!arguments.join(' ').contains("Help with the desktop."));
            const QString told = noted("instructions")[0].toString();
            QVERIFY(told.startsWith("Help with the desktop.") && told.contains("`act` is mcp__omargo__act"));
        } else if (kind == "agy") {
            QCOMPARE(after("--agent"), "omargo");
            const QString agent = noted("agent")[0].toString();
            for (const char *line : {"\ntools: []\n", "\nexcludeDefaultComponents: true\n", "\ncommandExecutionPolicy: off\n", "\n      act:\n        eager: true\n---\nHelp with the desktop."})
                QVERIFY2(agent.contains(line), line);
            QVERIFY(agent.contains("`act` is mcp_omargo_act"));
            QCOMPARE(noted("wentOut").size(), 0);
        } else {
            const QJsonValue agent = noted("session/new")[0]["_meta"]["agentProfile"];
            QCOMPARE(agent["tools"], (QJsonArray{"search_tool", "use_tool"}));
            const QString told = agent["prompt"].toString();
            QVERIFY(told.startsWith("Help with the desktop.") && told.contains("omargo__act: Does it.\nInput: {"));
            QCOMPARE(noted("session/new")[0]["_meta"]["systemPromptOverride"].toString(), told);
        }
        if (kind != "claude") {
            QStringList set;
            for (const QJsonValue &one : noted("session/set_config_option"))
                set << one["configId"].toString() + '=' + one["value"].toString();
            QCOMPARE(set, (QStringList{"model=small", kind == "agy" ? "thought_level=low" : "reasoning_effort=low"}));
        }
    }

    // It works as itself instead of with Omargo's tools, or can't show that it doesn't.
    void refusesOneThatKeepsItsOwnTools_data() {
        QTest::addColumn<QString>("kind");
        QTest::addColumn<QByteArray>("mode");
        QTest::addColumn<int>("handedOver");
        QTest::newRow("claude") << "claude" << QByteArray("own") << 1; // It says so with the first request.
        QTest::newRow("claude that doesn't say what it has") << "claude" << QByteArray("silent") << 1;
        QTest::newRow("claude too old") << "claude" << QByteArray("old") << 0;
        QTest::newRow("agy") << "agy" << QByteArray("own") << 0;
        QTest::newRow("agy without its lock") << "agy" << QByteArray("nohooks") << 0;
        QTest::newRow("agy too old") << "agy" << QByteArray("old") << 0;
        QTest::newRow("grok") << "grok" << QByteArray("own") << 0;
        QTest::newRow("grok too old") << "grok" << QByteArray("old") << 0;
        // What it calls a conversation goes into the paths that are thrown away.
        QTest::newRow("agy with a path for a name") << "agy" << QByteArray("badname") << 0;
        QTest::newRow("grok with a path for a name") << "grok" << QByteArray("badname") << 0;
    }
    void refusesOneThatKeepsItsOwnTools() {
        QFETCH(QString, kind);
        QFETCH(QByteArray, mode);
        QFETCH(int, handedOver);
        setMode(mode);
        Talk talk(kind, options(kind));
        talk.engine->send({"tool", {picture}});
        QTRY_COMPARE_WITH_TIMEOUT(talk.failed.size(), 1, 15000);
        QCOMPARE(talk.problem(), Engine::Problem::NotSetUp);
        QCOMPARE(talk.message(), QString("This version of %1 doesn't work with Omargo. Update it, or pick another AI in Settings.").arg(nameOf(kind)));
        QCOMPARE(talk.call.size(), 0);
        QCOMPARE(requests().size(), handedOver);
        const qint64 pid = noted("started")[0].toInteger();
        QTRY_VERIFY(!alive(pid));
    }

    void passesOnAToolCallAndItsAnswer_data() { addKinds(); }
    void passesOnAToolCallAndItsAnswer() {
        QFETCH(QString, kind);
        Talk talk(kind, options(kind));
        talk.engine->send({"tool", {}});
        QTRY_COMPARE(talk.call.size(), 1);
        QCOMPARE(talk.call[0][1].toString(), "act");
        QCOMPARE(talk.call[0][2].toJsonObject(), (QJsonObject{{"x", 3}}));
        talk.engine->answerTool(talk.callId(0), {"Pressed.", {picture}}, true);
        QTRY_COMPARE(talk.finished.size(), 1);
        // What it said before the call isn't its answer, but was there to read.
        QCOMPARE(talk.finished[0][0].toString(), "Saved.");
        QCOMPARE(talk.written(), "I press it.\n\nSaved.");

        const QJsonValue result = noted("answered")[0];
        QCOMPARE(result["isError"].toBool(), false);
        QCOMPARE(result["content"][0]["text"].toString(), "Pressed.");
        if (kind == "grok") { // It makes a text of a picture in there.
            QCOMPARE(result["content"].toArray().size(), 1);
            const QJsonValue beside = noted("_x.ai/interject")[0];
            QCOMPARE(beside["content"][1]["data"].toString(), pictureData);
            QVERIFY(beside["text"].toString().startsWith("[Omargo]"));
        } else {
            QCOMPARE(result["content"][1], (QJsonObject{{"type", "image"}, {"mimeType", "image/png"}, {"data", pictureData}}));
        }

        talk.engine->send({"tool", {}});
        QTRY_COMPARE(talk.call.size(), 2);
        talk.engine->answerTool(talk.callId(1), {"No.", {}}, false);
        QTRY_COMPARE(talk.finished.size(), 2);
        QCOMPARE(talk.finished[1][0].toString(), "That failed.");
    }

    void takesTwoToolCallsInATurn_data() { addKinds(); }
    void takesTwoToolCallsInATurn() {
        QFETCH(QString, kind);
        Talk talk(kind, options(kind));
        talk.engine->send({"two", {}});
        QTRY_COMPARE(talk.call.size(), kind == "grok" ? 2 : 1); // The others do them in turn.
        if (kind == "grok")
            talk.engine->answerTool(talk.callId(1), {"Second.", {}}, true);
        talk.engine->answerTool(talk.callId(0), {"First.", {}}, true);
        if (kind != "grok") {
            QTRY_COMPARE(talk.call.size(), 2);
            talk.engine->answerTool(talk.callId(1), {"Second.", {}}, true);
        }
        QTRY_COMPARE(talk.finished.size(), 1);
        QCOMPARE(noted("answered")[0]["content"][0]["text"].toString(), "First.");
        QCOMPARE(noted("answered")[1]["content"][0]["text"].toString(), "Second.");
    }

    void leavesOutWhatAProgramAddsToACall() {
        Talk talk("agy", options("agy"));
        talk.engine->send({"extra", {}});
        QTRY_COMPARE(talk.call.size(), 1);
        QCOMPARE(talk.call[0][2].toJsonObject(), (QJsonObject{{"x", 1}}));
    }

    void answersACallOfAToolThatIsNotThere_data() { addKinds(); }
    void answersACallOfAToolThatIsNotThere() {
        QFETCH(QString, kind);
        Talk talk(kind, options(kind));
        talk.engine->send({"unknown", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
        QCOMPARE(talk.finished[0][0].toString(), "There is no such tool.");
        QCOMPARE(talk.call.size(), 0);
    }

    // An AI can write any call it likes. What isn't there does nothing.
    void takesACallThatComesToNothing_data() { addKinds(); }
    void takesACallThatComesToNothing() {
        QFETCH(QString, kind);
        Talk talk(kind, options(kind));
        talk.engine->send({"hallucinate", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
        QCOMPARE(talk.finished[0][0].toString(), "Hm.");
        QCOMPARE(noted("did").size(), 0);
        if (kind == "grok")
            QCOMPARE(noted("choice")[0].toString(), "no");
    }

    void stopsOneThatActsAlone_data() { addKinds(); }
    void stopsOneThatActsAlone() {
        QFETCH(QString, kind);
        Talk talk(kind, options(kind));
        talk.engine->send({"wander", {}});
        QTRY_COMPARE(talk.failed.size(), 1);
        QCOMPARE(talk.message(), QString("%1 wanted to do something by itself, outside what Omargo allows, so Omargo stopped it.").arg(nameOf(kind)));
        QCOMPARE(noted("did").size(), 0);
        const qint64 pid = noted("started")[0].toInteger();
        QTRY_VERIFY(!alive(pid));
        QCOMPARE(talk.finished.size(), 0);
        talk.engine->send({"hello", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
    }

    void stopsOneThatUsesAnotherServer() {
        Talk talk("grok", options("grok"));
        talk.engine->send({"elsewhere", {}});
        QTRY_COMPARE(talk.failed.size(), 1);
        QCOMPARE(talk.message(), "Grok wanted to do something by itself, outside what Omargo allows, so Omargo stopped it.");
    }

    void saysMoreWithTheNextAnswer_data() { addKinds(); }
    void saysMoreWithTheNextAnswer() {
        QFETCH(QString, kind);
        Talk talk(kind, options(kind));
        talk.engine->send({"tool", {}});
        QTRY_COMPARE(talk.call.size(), 1);
        talk.engine->steer({"and be quick", {}});
        QCOMPARE(talk.caughtUp.size(), 0);
        talk.engine->answerTool(talk.callId(0), {"Pressed.", {}}, true);
        QCOMPARE(talk.caughtUp.size(), 1);
        QTRY_COMPARE(talk.finished.size(), 1);
        // Without a mark that only Omargo knows, Claude takes it for words of a window.
        const QString answer = noted("answered")[0]["content"][0]["text"].toString();
        const auto marked = QRegularExpression("^Pressed\\.\n\n(\\[user [0-9a-f]{8}\\]) The user says, while you work: and be quick$").match(answer);
        QVERIFY2(marked.hasMatch(), qPrintable(answer));
        const QString told = kind == "claude" ? noted("instructions")[0].toString() : kind == "agy" ? noted("agent")[0].toString()
                                              : noted("session/new")[0]["_meta"]["systemPromptOverride"].toString();
        QVERIFY(told.contains("after the mark " + marked.captured(1)));
        QCOMPARE(requests().size(), 1);
    }

    void saysMoreWhenTheAnswerWasJustDone_data() { addKinds(); }
    void saysMoreWhenTheAnswerWasJustDone() {
        QFETCH(QString, kind);
        Talk talk(kind, options(kind));
        connect(talk.engine.get(), &ProgramEngine::ready, this, [&] { talk.engine->steer({"hello", {}}); });
        talk.engine->send({"silent", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
        QCOMPARE(talk.finished[0][0].toString(), "Hello there.");
        QCOMPARE(talk.caughtUp.size(), 1);
        QCOMPARE(requests().size(), 2);
    }

    void interruptsAndGoesOn_data() { addKinds(); }
    void interruptsAndGoesOn() {
        QFETCH(QString, kind);
        Talk talk(kind, options(kind));
        for (const char *word : {"tool", "think"}) {
            talk.engine->send({word, {}});
            QTRY_COMPARE(requests().size(), word == QByteArray("tool") ? 1 : 3);
            if (word == QByteArray("tool"))
                QTRY_COMPARE(talk.call.size(), 1);
            talk.engine->interrupt();
            QVERIFY(!talk.engine->busy());
            const int before = talk.finished.size();
            talk.engine->send({"hello", {}});
            QTRY_COMPARE(talk.finished.size(), before + 1);
            QCOMPARE(talk.finished.last()[0].toString(), "Hello there.");
        }
        // An answer that comes too late is for nobody.
        talk.engine->answerTool(talk.callId(0), {"Pressed.", {}}, true);
        QCOMPARE(talk.failed.size(), 0);
        QCOMPARE(talk.call.size(), 1);
        QCOMPARE(noted("started").size(), 1);
        // The AI would go on with what was stopped.
        QVERIFY(textOf(requests()[1]).contains("(The request before this one was stopped"));
    }

    // What was still on its way when the user stopped it isn't the first step of what they ask next.
    void takesNoCallOfTheTurnBefore_data() { addKinds(); }
    void takesNoCallOfTheTurnBefore() {
        QFETCH(QString, kind);
        Talk talk(kind, options(kind));
        talk.engine->send({"late", {}});
        QTRY_COMPARE(requests().size(), 1);
        QTest::qWait(100); // It is at work by now.
        talk.engine->interrupt();
        talk.engine->send({"think", {}});
        QTRY_COMPARE(requests().size(), 2);
        QTRY_VERIFY(noted("late").size() == 1 || !talk.call.isEmpty());
        QCOMPARE(talk.call.size(), 0);
        QVERIFY(textOf(noted("late")[0]).contains("The user stopped this."));
        QCOMPARE(noted("started").size(), 1);
        QVERIFY(talk.engine->busy());
    }

    void leavesATurnThatWillNotEnd_data() { addKinds(); }
    void leavesATurnThatWillNotEnd() {
        QFETCH(QString, kind);
        Talk talk(kind, options(kind));
        talk.engine->send({"deaf", {}});
        QTRY_COMPARE(requests().size(), 1);
        talk.engine->interrupt();
        talk.engine->send({"hello", {}});
        QTRY_COMPARE_WITH_TIMEOUT(talk.finished.size(), 1, 10000);
        QCOMPARE(noted("started").size(), 2);
        QCOMPARE(talk.failed.size(), 0);
    }

    void dropsARequestThatIsInterruptedBeforeItGoesOut_data() { addKinds(); }
    void dropsARequestThatIsInterruptedBeforeItGoesOut() {
        QFETCH(QString, kind);
        Talk talk(kind, options(kind));
        talk.engine->send({"crash", {}});
        talk.engine->interrupt();
        QTRY_COMPARE(talk.ready.size(), 1);
        QCOMPARE(requests().size(), 0);
        QCOMPARE(talk.failed.size(), 0);
    }

    void leavesOneThatIsStuck_data() { addKinds(); }
    void leavesOneThatIsStuck() {
        QFETCH(QString, kind);
        ProgramEngine::Options quick = options(kind);
        quick.answersWithin = 300;
        Talk talk(kind, quick);
        talk.engine->send({"stuck", {}});
        QTRY_COMPARE(talk.failed.size(), 1);
        QCOMPARE(talk.message(), QString("%1 stopped unexpectedly. Try again.").arg(nameOf(kind)));
        talk.engine->send({"hello", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
    }

    void letsTheAiThinkAndTheUserWait_data() { addKinds(); }
    void letsTheAiThinkAndTheUserWait() {
        QFETCH(QString, kind);
        ProgramEngine::Options quick = options(kind);
        quick.answersWithin = 500;
        Talk talk(kind, quick);
        talk.engine->send({"tool", {}});
        QTRY_COMPARE(talk.call.size(), 1);
        // Omargo asks it something now and then, and it answers.
        const int before = log().size();
        QTRY_VERIFY(log().size() >= before + 3 || !talk.failed.isEmpty());
        QCOMPARE(talk.failed.size(), 0);
        talk.engine->answerTool(talk.callId(0), {"Pressed.", {}}, true);
        QTRY_COMPARE(talk.finished.size(), 1);
    }

    void failsWhenItCrashesInATurn_data() { addKinds(); }
    void failsWhenItCrashesInATurn() {
        QFETCH(QString, kind);
        Talk talk(kind, options(kind));
        talk.engine->send({"crash", {}});
        QTRY_COMPARE(talk.failed.size(), 1);
        QCOMPARE(talk.problem(), Engine::Problem::Failed);
        talk.engine->send({"hello", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
    }

    void saysWhatIsWrongWithIt_data() {
        QTest::addColumn<QString>("kind");
        QTest::addColumn<QByteArray>("mode");
        QTest::addColumn<QString>("message");
        QTest::addColumn<Engine::Problem>("problem");
        for (const QString &kind : kinds) {
            const QString name = nameOf(kind);
            QTest::addRow("%s missing", qPrintable(kind)) << kind << QByteArray("missing") << name + " isn't on this PC. Install it, or pick another AI in Settings." << Engine::Problem::NotSetUp;
            QTest::addRow("%s behind a launcher", qPrintable(kind)) << kind << QByteArray("launcher") << name + " isn't on this PC. Install it, or pick another AI in Settings." << Engine::Problem::NotSetUp;
            QTest::addRow("%s broken", qPrintable(kind)) << kind << QByteArray("broken") << name + " doesn't start the way Omargo needs it. Update it, or run it in a terminal to see what is wrong." << Engine::Problem::NotSetUp;
        }
        QTest::newRow("agy signed out") << "agy" << QByteArray("signedout") << "Antigravity isn't signed in with a plan. Run “agy” in a terminal and try again." << Engine::Problem::SignIn;
        QTest::newRow("grok signed out") << "grok" << QByteArray("signedout") << "Grok isn't signed in with a plan. Run “grok login” in a terminal and try again." << Engine::Problem::SignIn;
        // Which is paid for by use.
        QTest::newRow("claude with a key") << "claude" << QByteArray("key") << "Claude Code isn't signed in with a plan. Run “claude auth login” in a terminal and try again." << Engine::Problem::SignIn;
    }
    void saysWhatIsWrongWithIt() {
        QFETCH(QString, kind);
        QFETCH(QByteArray, mode);
        QFETCH(QString, message);
        QFETCH(Engine::Problem, problem);
        setMode(mode);
        if (mode == "missing")
            QVERIFY(QFile::remove(program(kind)));
        Talk talk(kind, options(kind));
        talk.engine->send({"tool", {}});
        QTRY_COMPARE(talk.failed.size(), 1);
        QCOMPARE(talk.message(), message);
        QCOMPARE(talk.problem(), problem);
        QVERIFY(!talk.engine->busy());
        QCOMPARE(talk.call.size(), 0);
        if (mode == "broken")
            QCOMPARE(noted("started").size(), 2);
    }

    // It says so before there is a conversation, and Omargo doesn't go on waiting for one.
    void saysThatThePlanIsUsedUp_data() {
        QTest::addColumn<QString>("kind");
        QTest::newRow("agy") << "agy";
        QTest::newRow("grok") << "grok";
    }
    void saysThatThePlanIsUsedUp() {
        QFETCH(QString, kind);
        setMode("limit");
        Talk talk(kind, options(kind));
        talk.engine->warmUp();
        QTRY_COMPARE(noted("session/new").size(), 1);
        QTRY_COMPARE(folders().size(), 0);
        talk.engine->send({"hello", {}});
        QTRY_COMPARE(talk.failed.size(), 1);
        QCOMPARE(talk.problem(), Engine::Problem::Limit);
        setMode("");
        talk.engine->send({"hello", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
    }

    // When there is no room for one more file, not even the start of it works out. That comes
    // in once Omargo is ready to hear it, and doesn't mean that there is no such program.
    void cannotEvenBegin() {
        ProgramRun run(program("claude"), nullptr);
        QVERIFY(run.prepare({}));
        int gone = 0;
        bool missing = true;
        run.onMessage = [](const QJsonObject &) {};
        run.onGone = [&](bool isMissing) {
            ++gone;
            missing = isMissing;
        };
        rlimit usual;
        QCOMPARE(getrlimit(RLIMIT_NOFILE, &usual), 0);
        const int next = dup(0);
        QVERIFY(next > 0);
        ::close(next);
        const rlimit none{rlim_t(next), usual.rlim_max};
        QCOMPARE(setrlimit(RLIMIT_NOFILE, &none), 0);
        run.start({}, QProcessEnvironment::systemEnvironment());
        const int during = gone;
        setrlimit(RLIMIT_NOFILE, &usual);
        QCOMPARE(during, 0);
        run.send({{"type", "hello"}});
        QTRY_COMPARE(gone, 1);
        QVERIFY(!missing);
    }

    void explainsWhatWentWrong_data() {
        QTest::addColumn<QString>("kind");
        QTest::addColumn<QString>("word");
        QTest::addColumn<Engine::Problem>("problem");
        const QList<QPair<QString, Engine::Problem>> all{
            {"signin", Engine::Problem::SignIn}, {"limit", Engine::Problem::Limit}, {"long", Engine::Problem::TooLong}, {"busy", Engine::Problem::Failed},
            {"network", Engine::Problem::Unreachable}, {"strange", Engine::Problem::Failed}};
        for (const QString &kind : kinds)
            for (const auto &[word, problem] : all)
                QTest::addRow("%s %s", qPrintable(kind), qPrintable(word)) << kind << word << problem;
        QTest::newRow("claude model") << "claude" << "model" << Engine::Problem::Unsupported;
        QTest::newRow("claude policy") << "claude" << "policy" << Engine::Problem::Refused;
        QTest::newRow("agy policy") << "agy" << "silent refusal" << Engine::Problem::Refused;
        QTest::newRow("grok policy") << "grok" << "silent refusal" << Engine::Problem::Refused;
    }
    void explainsWhatWentWrong() {
        QFETCH(QString, kind);
        QFETCH(QString, word);
        QFETCH(Engine::Problem, problem);
        Talk talk(kind, options(kind));
        talk.engine->send({word, {}});
        QTRY_COMPARE(talk.failed.size(), 1);
        QVERIFY2(talk.problem() == problem, qPrintable(talk.message()));
        QVERIFY(!talk.message().contains("secret-detail"));
        if (word == "limit")
            QCOMPARE(talk.message().contains(" until "), kind == "claude");
        if (word == "busy")
            QVERIFY(talk.message().contains("busy"));
        // And it goes on after.
        talk.engine->send({"hello", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
    }

    void anotherModelGoesOnWithTheConversation_data() { addKinds(); }
    void anotherModelGoesOnWithTheConversation() {
        QFETCH(QString, kind);
        Talk talk(kind, options(kind));
        talk.engine->send({"hello", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
        QVERIFY(!talk.engine->goOnWith({}));
        QVERIFY(talk.engine->goOnWith({"small"}));
        talk.engine->send({"hello", {}});
        QTRY_COMPARE(talk.finished.size(), 2);
        QCOMPARE(noted("started").size(), 1);
        QString set;
        for (const QJsonObject &entry : log())
            if (entry["request"]["subtype"] == "set_model")
                set = entry["request"]["model"].toString();
            else if (entry["params"]["configId"] == "model")
                set = entry["params"]["value"].toString();
        QCOMPARE(set, "small");
    }

    void saysWhenAModelIsGone_data() { addKinds(); }
    void saysWhenAModelIsGone() {
        QFETCH(QString, kind);
        if (kind == "claude")
            QSKIP("It says so with the answer: see explainsWhatWentWrong().");
        Talk talk(kind, options(kind, "gone"));
        talk.engine->send({"think", {}});
        QTRY_COMPARE(talk.failed.size(), 1);
        QCOMPARE(talk.problem(), Engine::Problem::Unsupported);
    }

    void startsOver_data() { addKinds(); }
    void startsOver() {
        QFETCH(QString, kind);
        Talk talk(kind, options(kind));
        talk.engine->warmUp();
        QTRY_COMPARE(talk.ready.size(), 1);
        // Nothing was said yet.
        talk.engine->reset();
        talk.engine->setUp("Help with the desktop.", tools());
        QTest::qWait(100);
        QCOMPARE(noted("started").size(), 1);
        talk.engine->send({"hello", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
        talk.engine->reset();
        // Right away, and not when there is a request.
        QTRY_COMPARE(talk.ready.size(), 2);
        QCOMPARE(noted("started").size(), 2);
        talk.engine->setUp("Help otherwise.", tools("other"));
        QTRY_COMPARE(talk.ready.size(), 3);
        QTRY_COMPARE(noted("tools").size(), 3);
        QCOMPARE(noted("tools")[2][0]["name"].toString(), "other");
        QCOMPARE(talk.failed.size(), 0);
    }

    // What it keeps of a conversation on this PC doesn't stay there.
    void leavesNothingBehind_data() { addKinds(); }
    void leavesNothingBehind() {
        QFETCH(QString, kind);
        {
            Talk talk(kind, options(kind));
            talk.engine->send({"hello", {picture}});
            QTRY_COMPARE(talk.finished.size(), 1);
            QCOMPARE(folders().size(), 1);
            QFile who(m_directory->filePath("cache/omargo/programs/" + folders()[0] + "/program"));
            QVERIFY(who.open(QIODevice::ReadOnly));
            QCOMPARE(who.readAll(), ProgramRun::whoIs(noted("started")[0].toInteger()));
        }
        QTRY_COMPARE(folders().size(), 0);
        const qint64 pid = noted("started")[0].toInteger();
        QVERIFY(!alive(pid));
        if (kind == "agy") {
            QCOMPARE(QDir(m_directory->filePath("brain")).entryList(QDir::Dirs | QDir::NoDotAndDotDot), QStringList());
            QCOMPARE(QDir(m_directory->filePath("annotations")).entryList(QDir::Files), QStringList());
            QTRY_COMPARE(noted("cleaned").size(), 1);
            QCOMPARE(noted("cleaned")[0][0].toString(), "--yes");
        }
        if (kind == "grok")
            QCOMPARE(QDir(m_directory->filePath("grokhome/sessions")).entryList(QDir::Dirs | QDir::NoDotAndDotDot), QStringList());
    }

    void cleansUpAfterAnOmargoThatWasKilled() {
        const QByteArray here = ProgramRun::whoIs(getpid()), parent = ProgramRun::whoIs(getppid());
        QCOMPARE(here.split(' ').size(), 3);
        const QString ofTheUser = m_directory->filePath("of-the-user");
        QVERIFY(QDir().mkpath(ofTheUser + "/inside/deeper"));
        // Nothing but whole paths, and none that goes back up. An empty one is the folder that
        // Omargo itself is in, so here that is one that may go.
        const QString before = QDir::currentPath();
        QVERIFY(QDir::setCurrent(ofTheUser + "/inside"));
        const auto back = qScopeGuard([&before] { QDir::setCurrent(before); });
        leave("dead", "99999999", {}, {"", "deeper", ofTheUser + "/inside/..", ofTheUser + "/inside/../../of-the-user"});
        leave("alive", parent);
        // The number of one that runs now, from before the PC was started again.
        leave("before", here.left(here.lastIndexOf(' ')) + " another-start");
        leave("same number", QByteArray::number(getpid()) + " 1" + here.mid(here.lastIndexOf(' ')));
        leave("nobody", "");
        leave("program gone", "99999999", "99999998");
        // One that ended without anybody noticing is still in the list of the PC.
        const pid_t unnoticed = fork();
        if (!unnoticed) {
            pause();
            _exit(0);
        }
        leave("program ended", "99999999", ProgramRun::whoIs(unnoticed));
        QVERIFY(alive(unnoticed));
        ::kill(unnoticed, SIGKILL);
        const auto noticed = qScopeGuard([unnoticed] { waitpid(unnoticed, nullptr, 0); });
        QTRY_VERIFY(!alive(unnoticed));
        // It would write everything down again.
        leave("program still ending", "99999999", parent);
        ProgramRun run("nothing", nullptr);
        QVERIFY(run.prepare({}));
        for (const char *gone : {"dead", "before", "same number", "nobody", "program gone", "program ended"})
            QVERIFY2(!isLeft(gone), gone);
        QVERIFY(isLeft("alive") && isLeft("program still ending"));
        QVERIFY(QFileInfo::exists(ofTheUser + "/inside/deeper"));
        QTRY_COMPARE(noted("cleaned").size(), 6);
    }

    // All the way: this program again, as an Omargo that quits with a conversation open.
    void leavesNothingBehindWhenItQuits_data() { addKinds(); }
    void leavesNothingBehindWhenItQuits() {
        QFETCH(QString, kind);
        QProcess omargo;
        omargo.start(QCoreApplication::applicationFilePath(), {"quits", kind, program(kind), bridge()});
        QTRY_COMPARE_WITH_TIMEOUT(omargo.state(), QProcess::NotRunning, 15000);
        QCOMPARE(omargo.exitCode(), 0);
        QCOMPARE(requests().size(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(folders().size(), 0, 12000);
        QVERIFY(!alive(noted("started")[0].toInteger()));
        const auto kept = [&](const QString &where) { return QDir(m_directory->filePath(where)).entryList(QDir::AllEntries | QDir::NoDotAndDotDot); };
        for (const char *where : {"brain", "annotations", "grokhome/sessions", "claudehome/projects"})
            QCOMPARE(kept(where), QStringList());
        if (kind == "agy")
            QTRY_COMPARE(noted("cleaned").size(), 1);
    }

    // Omargo doesn't see its programs end when it quits, so another process does.
    void cleansUpAfterAnOmargoThatQuits_data() {
        QTest::addColumn<bool>("listens");
        QTest::newRow("the program ends") << true;
        QTest::newRow("the program doesn't listen") << false;
    }
    void cleansUpAfterAnOmargoThatQuits() {
        QFETCH(bool, listens);
        QProcess omargo, agy, cleaning;
        omargo.start("sleep", {"60"});
        agy.start("sleep", {"60"});
        QVERIFY(omargo.waitForStarted() && agy.waitForStarted());
        const QByteArray owner = ProgramRun::whoIs(omargo.processId());
        leave("one", owner, ProgramRun::whoIs(agy.processId()));
        leave("never started", owner);
        leave("another omargo", ProgramRun::whoIs(getpid()));
        cleaning.start(bridge(), {"clean-up", QString::fromLatin1(owner)});
        QVERIFY(cleaning.waitForStarted());
        QTest::qWait(400);
        QVERIFY(isLeft("one") && isLeft("never started"));
        omargo.kill();
        QVERIFY(omargo.waitForFinished());
        QTRY_VERIFY(!isLeft("never started"));
        QVERIFY(isLeft("one"));
        // Whoever logs out asks everything to end.
        cleaning.terminate();
        if (listens)
            agy.terminate();
        QTRY_VERIFY_WITH_TIMEOUT(!isLeft("one"), 12000);
        QTRY_COMPARE(cleaning.state(), QProcess::NotRunning);
        QCOMPARE(cleaning.exitCode(), 0);
        QCOMPARE(cleaning.exitStatus(), QProcess::NormalExit);
        QTRY_COMPARE(agy.state(), QProcess::NotRunning);
        QVERIFY(isLeft("another omargo"));
        QTRY_COMPARE(noted("cleaned").size(), 2);
    }

    void endsOneThatDoesNotListen() {
        setMode("stubborn");
        {
            Talk talk("claude", options("claude"));
            talk.engine->send({"hello", {}});
            QTRY_COMPARE(talk.finished.size(), 1);
        }
        // Its input was closed too, but not every program looks at that.
        const qint64 pid = noted("started")[0].toInteger();
        QTRY_VERIFY_WITH_TIMEOUT(!alive(pid), 12000);
        QTRY_COMPARE(folders().size(), 0);
    }

    void asksNoOneWhenOmargoIsGone_data() {
        QTest::addColumn<QByteArray>("question");
        QTest::newRow("a question") << QByteArray("{\"hookEventName\":\"PreToolUse\"}");
        QTest::newRow("nonsense") << QByteArray("nonsense");
        QTest::newRow("nothing") << QByteArray();
    }
    void asksNoOneWhenOmargoIsGone() {
        QFETCH(QByteArray, question);
        QProcess process;
        process.start(bridge(), {"bridge", m_directory->filePath("nowhere"), "hook"});
        process.write(question);
        process.closeWriteChannel();
        QVERIFY(process.waitForFinished());
        QCOMPARE(process.exitCode(), 0);
        QCOMPARE(QJsonDocument::fromJson(process.readAllStandardOutput())["decision"].toString(), "deny");
    }

    // Omarchy puts a launcher in front of it, which gives it the folder of the account that
    // the user picked.
    void knowsTheFolderOfAnotherAccount() {
        const QString launcher = m_directory->filePath("accounts/grok"), sessions = m_directory->filePath("other/sessions");
        QVERIFY(QDir(m_directory->path()).mkpath("accounts"));
        QFile file(launcher);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QString("#!/bin/bash\nexport GROK_HOME='%1'\nexec '%2' \"$@\"\n").arg(m_directory->filePath("other"), program("grok")).toUtf8());
        file.close();
        QVERIFY(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        ProgramEngine::Options with = options("grok");
        with.program = launcher;
        const auto kept = [&] { return QDir(sessions).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).size(); };
        {
            Talk talk("grok", with);
            talk.engine->send({"hello", {}});
            QTRY_COMPARE(talk.finished.size() + talk.failed.size(), 1);
            QCOMPARE(talk.failed.size(), 0);
            QCOMPARE(kept(), 1);
        }
        QTRY_COMPARE(folders().size(), 0);
        QCOMPARE(kept(), 0);
        // Also when it only looks who is signed in, and when nobody is.
        for (const char *mode : {"", "signedout"}) {
            setMode(mode);
            QObject context;
            int told = 0;
            GrokEngine::look(launcher, ProgramEngine::Look::Account, &context, [&](const ProgramEngine::Account &) { ++told; });
            QTRY_COMPARE(told, 1);
            QTRY_COMPARE(folders().size(), 0);
            QVERIFY(QFileInfo::exists(sessions));
            QCOMPARE(kept(), 0);
        }
    }

    // Claude Code keeps no conversation, only an empty folder for each. Here Omargo's own
    // folder is somewhere else than it seems, and the account has a place of its own.
    void leavesNoEmptyFolder() {
        QVERIFY(QDir(m_directory->path()).mkpath("accounts") && QDir(m_directory->path()).mkpath("a.real_place"));
        QVERIFY(QFile::link(m_directory->filePath("a.real_place"), m_directory->filePath("cache")));
        const QString launcher = m_directory->filePath("accounts/claude"), projects = m_directory->filePath("other/projects");
        QFile file(launcher);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QString("#!/bin/bash\nexport CLAUDE_CONFIG_DIR='%1'\nexec '%2' \"$@\"\n").arg(m_directory->filePath("other"), program("claude")).toUtf8());
        file.close();
        QVERIFY(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QDir().mkpath(projects + "/of-the-user"));
        ProgramEngine::Options with = options("claude");
        with.program = launcher;
        {
            Talk talk("claude", with);
            talk.engine->send({"hello", {}});
            QTRY_COMPARE(talk.finished.size() + talk.failed.size(), 1);
            QCOMPARE(talk.failed.size(), 0);
            QCOMPARE(QDir(projects).entryList(QDir::Dirs | QDir::NoDotAndDotDot).size(), 2);
        }
        QTRY_COMPARE(folders().size(), 0);
        QCOMPARE(QDir(projects).entryList(QDir::Dirs | QDir::NoDotAndDotDot), QStringList("of-the-user"));
    }

    // What was still going on for it is over too, before it is really gone.
    void endsWhileItOpens() {
        setMode("unsure");
        Talk talk("grok", options("grok"));
        talk.engine->warmUp();
        QTRY_COMPARE(noted("session/new").size(), 1);
        QTest::qWait(120); // Omargo looks whether it is sure by now.
        QCOMPARE(talk.ready.size(), 0);
        ::kill(pid_t(noted("started")[0].toInteger()), SIGKILL);
        // Its end and the next look then come in at the same moment.
        QTest::qSleep(200);
        QTest::qWait(50);
        setMode("");
        talk.engine->send({"hello", {}});
        QTRY_COMPARE(talk.finished.size(), 1);
    }

    void canBeFoundByMoreWords() {
        ToolPort port;
        QVERIFY(port.open(m_directory->filePath("port"), tools()));
        port.addWords("act", "To click.");
        port.addWords("other", "To fly.");
        QLocalSocket client;
        client.connectToServer(m_directory->filePath("port"));
        client.write("tools\n{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\"}\n");
        QTRY_VERIFY(client.canReadLine());
        const QJsonArray listed = QJsonDocument::fromJson(client.readLine())["result"]["tools"].toArray();
        QCOMPARE(listed.size(), 1);
        QCOMPARE(listed[0]["description"].toString(), "Does it. To click.");
        QCOMPARE(listed[0]["inputSchema"].toObject(), tools().at(0).toObject()["parameters"].toObject());
    }

    void hearsNothingOnceItIsClosed() {
        ToolPort port;
        QVERIFY(port.open(m_directory->filePath("port"), tools()));
        int asked = 0;
        port.onHook = [&](const QJsonObject &, const ToolPort::Decide &) { ++asked; };
        QSignalSpy known(&port, &ToolPort::toolsKnown), called(&port, &ToolPort::called);
        QLocalSocket client, hook;
        for (QLocalSocket *one : {&client, &hook}) {
            one->connectToServer(m_directory->filePath("port"));
            QVERIFY(one->waitForConnected());
        }
        client.write("tools\n");
        hook.write("hook\n");
        QTest::qWait(50);
        port.close();
        client.write("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\"}\n"
                     "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/call\",\"params\":{\"name\":\"act\",\"arguments\":{}}}\n");
        hook.write("{\"hookEventName\":\"SessionStart\"}\n");
        QTest::qWait(100);
        QCOMPARE(known.size() + called.size() + asked, 0);
        QLocalSocket late;
        late.connectToServer(m_directory->filePath("port"));
        QVERIFY(!late.waitForConnected(200));
    }

    // Whoever found the port gets nothing done outside a request.
    void takesNoCallsOutsideATurn() {
        ToolPort port;
        QVERIFY(port.open(m_directory->filePath("port"), tools()));
        QCOMPARE(QFile::permissions(m_directory->filePath("port")) & (QFile::ReadGroup | QFile::WriteGroup | QFile::ReadOther | QFile::WriteOther), QFile::Permissions());
        QLocalSocket client;
        client.connectToServer(m_directory->filePath("port"));
        client.write("hook\n{\"hookEventName\":\"PreToolUse\"}\n");
        QTRY_VERIFY(client.canReadLine());
        QCOMPARE(QJsonDocument::fromJson(client.readLine())["decision"].toString(), "deny");
    }

    void tellsWhoIsSignedIn_data() {
        QTest::addColumn<QString>("kind");
        QTest::addColumn<QByteArray>("mode");
        QTest::addColumn<bool>("installed");
        QTest::addColumn<bool>("signedIn");
        QTest::addColumn<QString>("plan");
        QTest::addColumn<QStringList>("models");
        QTest::addColumn<ProgramEngine::Trouble>("trouble");
        const auto none = ProgramEngine::Trouble::None, silent = ProgramEngine::Trouble::Silent, unfit = ProgramEngine::Trouble::Unfit;
        QTest::newRow("claude") << "claude" << QByteArray() << true << true << "Max" << QStringList{"default", "small"} << none;
        QTest::newRow("agy") << "agy" << QByteArray() << true << true << "Google AI Pro" << QStringList{"best", "small"} << none;
        QTest::newRow("grok") << "grok" << QByteArray() << true << true << "" << QStringList{"best", "small", "best-orchestrator"} << none;
        for (const QString &kind : kinds) {
            QTest::addRow("%s signed out", qPrintable(kind)) << kind << QByteArray("signedout") << true << false << "" << QStringList() << none;
            QTest::addRow("%s missing", qPrintable(kind)) << kind << QByteArray("missing") << false << false << "" << QStringList() << none;
            QTest::addRow("%s behind a launcher", qPrintable(kind)) << kind << QByteArray("launcher") << false << false << "" << QStringList() << none;
        }
        for (const char *kind : {"agy", "grok"}) {
            // That says nothing about who is signed in.
            QTest::addRow("%s without internet", kind) << kind << QByteArray("network") << true << false << "" << QStringList() << silent;
            QTest::addRow("%s used up", kind) << kind << QByteArray("limit") << true << false << "" << QStringList() << ProgramEngine::Trouble::Limit;
            QTest::addRow("%s too old", kind) << kind << QByteArray("old") << true << false << "" << QStringList() << unfit;
            QTest::addRow("%s that ends", kind) << kind << QByteArray("broken") << true << false << "" << QStringList() << unfit;
        }
        QTest::newRow("claude too old") << "claude" << QByteArray("old") << true << true << "Max" << QStringList() << unfit;
        QTest::newRow("claude that ends") << "claude" << QByteArray("broken") << true << true << "Max" << QStringList() << unfit;
        QTest::newRow("claude with a key") << "claude" << QByteArray("key") << true << false << "" << QStringList() << none;
        QTest::newRow("claude without a plan") << "claude" << QByteArray("console") << true << false << "" << QStringList() << none;
    }
    void tellsWhoIsSignedIn() {
        QFETCH(QString, kind);
        QFETCH(QByteArray, mode);
        setMode(mode);
        if (mode == "missing")
            QVERIFY(QFile::remove(program(kind)));
        QObject context;
        int told = 0;
        ProgramEngine::Account account;
        const auto tell = [&](const ProgramEngine::Account &all) {
            account = all;
            ++told;
        };
        if (kind == "claude")
            ClaudeEngine::look(program(kind), &context, tell);
        else if (kind == "agy")
            AntigravityEngine::look(program(kind), ProgramEngine::Look::Account, &context, tell);
        else
            GrokEngine::look(program(kind), ProgramEngine::Look::Account, &context, tell);
        QTRY_COMPARE(told, 1);
        QTEST(account.installed, "installed");
        QTEST(account.signedIn, "signedIn");
        QTEST(account.plan, "plan");
        QTEST(account.trouble, "trouble");
        QStringList models;
        for (const ProgramEngine::Model &model : account.models)
            models << model.id;
        QTEST(models, "models");
        QTRY_COMPARE(folders().size(), 0);
        QCOMPARE(told, 1);
        QCOMPARE(requests().size(), 0);
        QCOMPARE(QDir(m_directory->filePath("grokhome/sessions")).entryList(QDir::AllEntries | QDir::NoDotAndDotDot), QStringList());
    }

    // For a list of what there is, without a word to their makers.
    void seesWhatIsHere_data() {
        QTest::addColumn<QString>("kind");
        QTest::addColumn<bool>("installed");
        for (const char *kind : {"agy", "grok"}) {
            QTest::addRow("%s", kind) << kind << true;
            QTest::addRow("%s missing", kind) << kind << false;
        }
    }
    void seesWhatIsHere() {
        QFETCH(QString, kind);
        QFETCH(bool, installed);
        setMode(installed ? "" : "launcher");
        QObject context;
        int told = 0;
        ProgramEngine::Account account;
        const auto tell = [&](const ProgramEngine::Account &all) {
            account = all;
            ++told;
        };
        kind == "agy" ? AntigravityEngine::look(program(kind), ProgramEngine::Look::Here, &context, tell)
                      : GrokEngine::look(program(kind), ProgramEngine::Look::Here, &context, tell);
        QTRY_COMPARE(told, 1);
        QCOMPARE(account.installed, installed);
        QCOMPARE(account.unasked, installed);
        QTRY_COMPARE(folders().size(), 0);
        QCOMPARE(noted("session/new").size(), 0);
    }

    void saysNothingToWhoIsGone_data() { addKinds(); }
    void saysNothingToWhoIsGone() {
        QFETCH(QString, kind);
        bool told = false;
        {
            QObject context;
            const auto tell = [&](const ProgramEngine::Account &) { told = true; };
            kind == "claude" ? ClaudeEngine::look(program(kind), &context, tell)
                             : kind == "agy" ? AntigravityEngine::look(program(kind), ProgramEngine::Look::Account, &context, tell) : GrokEngine::look(program(kind), ProgramEngine::Look::Account, &context, tell);
        }
        QTest::qWait(300);
        QVERIFY(!told);
    }
};

int main(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    const QStringList arguments = app.arguments();
    if (arguments.value(1) == "clean-up")
        return ProgramRun::cleanUpAfter(arguments.value(2).toLatin1());
    if (arguments.value(1) == "quits") {
        const std::unique_ptr<ProgramEngine> engine(ProgramEngineTests::make(arguments.value(2), {arguments.value(3), {}, arguments.value(4)}));
        QObject::connect(engine.get(), &Engine::textDelta, &app, &QCoreApplication::quit);
        QObject::connect(engine.get(), &Engine::failed, &app, [] { QCoreApplication::exit(1); });
        engine->setUp("Help with the desktop.", tools());
        engine->send({"hello", {picture}});
        return app.exec();
    }
    ProgramEngineTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "programengine_tests.moc"
