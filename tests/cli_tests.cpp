#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTextStream>
#include <QtTest>
#include <algorithm>
#include <cstdio>
#include <future>
#include <memory>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "cli.h"

namespace {

struct Result {
    std::optional<int> code;
    QString out;
    QString err;
};

// `omargo <arguments>`, while this thread goes on being the running Omargo.
Result omargo(const QStringList &arguments) {
    auto running = std::async(std::launch::async, [arguments] {
        Result result;
        QTextStream out(&result.out), err(&result.err);
        result.code = Cli::run(QStringList{"omargo"} + arguments, out, err);
        out.flush();
        err.flush();
        return result;
    });
    while (running.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        QTest::qWait(1);
    return running.get();
}

// What a crash leaves behind: a socket with nobody at the other end.
bool leaveSocket(const QString &path) {
    const int descriptor = ::socket(AF_UNIX, SOCK_STREAM, 0);
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    qstrncpy(address.sun_path, QFile::encodeName(path).constData(), sizeof address.sun_path);
    const bool bound = ::bind(descriptor, reinterpret_cast<sockaddr *>(&address), sizeof address) == 0;
    ::close(descriptor);
    return bound && QFileInfo::exists(path);
}

} // namespace

class CliTests : public QObject {
    Q_OBJECT

private slots:
    void init() {
        m_directory = std::make_unique<QTemporaryDir>();
        m_before = qgetenv("XDG_RUNTIME_DIR");
        qputenv("XDG_RUNTIME_DIR", m_directory->path().toUtf8());
    }
    void cleanup() { qputenv("XDG_RUNTIME_DIR", m_before); }

    void explainsItself() {
        QCoreApplication::setApplicationVersion("1.2.3");
        const Result help = omargo({"--help"});
        QCOMPARE(help.code, 0);
        for (const char *command : {"start --hidden", "toggle", "talk", "talk-end", "ask", "stop", "settings", "status", "debug [on|off]", "debug mark", "quit"})
            QVERIFY2(help.out.contains(QString("  omargo ") + command), command);
        QVERIFY(help.out.contains("still asks you before a risky step"));
        QCOMPARE(omargo({"-h"}).out, help.out);
        const Result version = omargo({"--version"});
        QCOMPARE(version.code, 0);
        QCOMPARE(version.out, "omargo 1.2.3\n");
    }

    void startsWhenNothingIsRunning() {
        QVERIFY(!omargo({}).code);
        QVERIFY(!omargo({"start"}).code);
        QVERIFY(!omargo({"start", "--hidden"}).code);
        // The launcher offers it whether or not Omargo runs.
        QVERIFY(!omargo({"settings"}).code);
        QVERIFY(Cli::startsHidden({"omargo", "start", "--hidden"}));
        QVERIFY(!Cli::startsHidden({"omargo"}));
        QVERIFY(!Cli::startsHidden({"omargo", "start"}));
        QVERIFY(leaveSocket(socket()));
        QVERIFY(!omargo({}).code);
    }

    void saysWhenNothingIsRunning() {
        for (const QStringList &command : {QStringList{"toggle"}, {"talk"}, {"talk-end"}, {"ask", "hello"}, {"stop"},
                                           {"status"}, {"quit"}}) {
            const Result result = omargo(command);
            QCOMPARE(result.code, 1);
            QCOMPARE(result.err, "Omargo isn't running. Start it with: omargo\n");
            QCOMPARE(result.out, "");
        }
        const Result status = omargo({"status", "--json"});
        QCOMPARE(status.code, 1);
        QCOMPARE(status.out, "{\"running\":false}\n");
    }

    void refusesWhatItDoesNotKnow() {
        for (const QStringList &command : {QStringList{"dance"}, {"open"}, {"toggle", "now"}, {"start", "--quietly"},
                                           {"status", "--xml"}, {"debug", "maybe"}, {"debug", "on", "off"}, {"--hidden"}, {"confirm"}, {"approve"}}) {
            const Result result = omargo(command);
            QCOMPARE(result.code, 1);
            QVERIFY2(result.err.contains(command.join(' ')) && result.err.contains("omargo --help"), qPrintable(result.err));
        }
        QVERIFY(omargo({"ask"}).err.startsWith("Say what you want to ask"));
        QVERIFY(omargo({"ask", " "}).err.startsWith("Say what you want to ask"));
        QVERIFY(omargo({"ask", QString(70000, 'a')}).err.contains("too long"));
    }

    void needsASession() {
        qunsetenv("XDG_RUNTIME_DIR");
        for (const QStringList &command : {QStringList{}, {"toggle"}}) {
            const Result result = omargo(command);
            QCOMPARE(result.code, 1);
            QVERIFY(result.err.contains("XDG_RUNTIME_DIR"));
        }
        QCOMPARE(omargo({"--help"}).code, 0);
        Cli cli;
        QString error;
        QVERIFY(!cli.listen(&error));
        QVERIFY(error.contains("XDG_RUNTIME_DIR"));
    }

    void passesCommandsOn_data() {
        QTest::addColumn<QStringList>("arguments");
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("text");
        QTest::newRow("nothing") << QStringList{} << "open" << "";
        QTest::newRow("start") << QStringList{"start"} << "open" << "";
        for (const char *name : {"toggle", "listen", "talk", "talk-end", "stop", "settings", "quit"})
            QTest::newRow(name) << QStringList{name} << name << "";
        QTest::newRow("ask") << QStringList{"ask", "open", "my downloads"} << "ask" << "open my downloads";
        QTest::newRow("ask about an option") << QStringList{"ask", "--help", "me"} << "ask" << "--help me";
        QTest::newRow("ask on two lines") << QStringList{"ask", QString::fromUtf8("één\n\"twee\"")} << "ask"
                                          << QString::fromUtf8("één\n\"twee\"");
        QTest::newRow("ask a lot") << QStringList{"ask", QString(65000, 'a')} << "ask" << QString(65000, 'a');
    }
    void passesCommandsOn() {
        QFETCH(QStringList, arguments);
        QFETCH(QString, name);
        QFETCH(QString, text);
        Cli cli;
        QVERIFY(cli.listen());
        QSignalSpy received(&cli, &Cli::received);
        const Result result = omargo(arguments);
        QCOMPARE(result.code, 0);
        QCOMPARE(result.out + result.err, "");
        QTRY_COMPARE(received.size(), 1);
        const auto command = received[0][0].value<Cli::Command>();
        QCOMPARE(command.name, name);
        QCOMPARE(command.text, text);
    }

    void startingHiddenDisturbsNothing() {
        Cli cli;
        QVERIFY(cli.listen());
        QSignalSpy received(&cli, &Cli::received);
        QCOMPARE(omargo({"start", "--hidden"}).code, 0);
        QTest::qWait(50);
        QCOMPARE(received.size(), 0);
        // And whoever only looked in doesn't keep the next one waiting.
        QCOMPARE(omargo({"toggle"}).code, 0);
    }

    void debugging() {
        Cli cli;
        QVERIFY(cli.listen());
        QSignalSpy received(&cli, &Cli::received);
        QJsonObject log{{"on", false}, {"path", ""}, {"problem", ""}};
        QStringList wishes;
        cli.setDebug([&](const QString &wish) {
            wishes << wish;
            if (wish == "on" || wish == "off")
                log["on"] = wish == "on";
            if (wish == "on")
                log["path"] = "/state/omargo-debug-1.log";
            return log;
        });
        QCOMPARE(omargo({"debug"}).out, "The debug log is off.\n");
        Result result = omargo({"debug", "mark"});
        QVERIFY(result.code == 1 && result.out.contains("nothing to mark"));
        result = omargo({"debug", "on"});
        QVERIFY(result.code == 0 && result.out.startsWith("The debug log is on: /state/omargo-debug-1.log\n") && result.out.contains("before you share it"));
        result = omargo({"debug", "mark"});
        QVERIFY(result.code == 0 && result.out.startsWith("Marked in /state/"));
        QCOMPARE(omargo({"debug", "off"}).out, "The debug log is off. The last one is /state/omargo-debug-1.log\n");
        log["problem"] = "It can't be written.";
        result = omargo({"debug", "on"});
        QVERIFY(result.code == 1 && result.out == "It can't be written.\n");
        QCOMPARE(wishes, QStringList({"", "mark", "on", "mark", "off", "on"}));
        QCOMPARE(received.size(), 0);
    }

    void tellsItsStatus() {
        Cli cli;
        QVERIFY(cli.listen());
        QSignalSpy received(&cli, &Cli::received);
        QCOMPARE(omargo({"status"}).out, "Omargo is running.\n");
        QCOMPARE(omargo({"status", "--json"}).out, "{\"running\":true}\n");
        cli.setStatus([] { return QJsonObject{{"state", "listening"}, {"steps", 3}, {"model", ""}}; });
        const Result plain = omargo({"status"}), json = omargo({"status", "--json"});
        QCOMPARE(plain.code, 0);
        QCOMPARE(plain.out, "Omargo is running.\n  state: listening\n  steps: 3\n");
        QCOMPARE(json.code, 0);
        QCOMPARE(QJsonDocument::fromJson(json.out.toUtf8()).object(),
                 (QJsonObject{{"running", true}, {"state", "listening"}, {"steps", 3}, {"model", ""}}));
        QCOMPARE(received.size(), 0);
    }

    void onlyOneRuns() {
        auto first = std::make_unique<Cli>();
        QVERIFY(first->listen());
        QSignalSpy received(first.get(), &Cli::received);
        Cli second;
        QString error;
        QVERIFY(!second.listen(&error));
        QCOMPARE(error, "Omargo is already running.");
        // The first still has its socket.
        QCOMPARE(omargo({"toggle"}).code, 0);
        QTRY_COMPARE(received.size(), 1);
        QCOMPARE(QDir(m_directory->path()).entryList(QDir::AllEntries | QDir::System | QDir::NoDotAndDotDot),
                 QStringList{"omargo.sock"});

        first.reset();
        QVERIFY(!QFileInfo::exists(socket()));
        QVERIFY(second.listen(&error));
    }

    void recoversFromACrash() {
        QProcess crashed;
        crashed.start(QCoreApplication::applicationFilePath(), {"--serve"});
        QVERIFY(crashed.waitForReadyRead());
        QCOMPARE(crashed.readAll(), "listening\n");
        crashed.kill();
        QVERIFY(crashed.waitForFinished());
        QVERIFY(QFileInfo::exists(socket()));

        Cli cli;
        QString error;
        QVERIFY2(cli.listen(&error), qPrintable(error));
        QCOMPARE(omargo({"toggle"}).code, 0);
    }

    // Login and an impatient press of the shortcut, with the socket of a crash
    // in the way.
    void onlyOneOfManyStarts() {
        for (int round = 0; round < 10; ++round) {
            QFile::remove(socket());
            QVERIFY(leaveSocket(socket()));
            std::vector<std::unique_ptr<QProcess>> all;
            for (int i = 0; i < 4; ++i) {
                all.push_back(std::make_unique<QProcess>());
                all.back()->start(QCoreApplication::applicationFilePath(), {"--serve"});
            }
            int listening = 0;
            for (const auto &one : all) {
                QVERIFY(one->waitForReadyRead());
                listening += one->readAll() == "listening\n";
            }
            for (const auto &one : all) {
                one->kill();
                one->waitForFinished();
            }
            QCOMPARE(listening, 1);
        }
    }

    void isForThisUserOnly() {
        const Cli cli;
        QVERIFY(const_cast<Cli &>(cli).listen());
        const auto others = QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup | QFile::ReadOther | QFile::WriteOther
            | QFile::ExeOther;
        QVERIFY(!(QFileInfo(socket()).permissions() & others));
    }

    void withstandsNonsense_data() {
        QTest::addColumn<QByteArray>("message");
        QTest::newRow("nothing") << QByteArray("\n");
        QTest::newRow("not JSON") << QByteArray("toggle\n");
        QTest::newRow("a list") << QByteArray("[\"toggle\"]\n");
        QTest::newRow("unknown") << QByteArray("{\"command\":\"confirm\"}\n");
        QTest::newRow("a number") << QByteArray("{\"command\":1}\n");
        QTest::newRow("an empty question") << QByteArray("{\"command\":\"ask\",\"text\":\" \"}\n");
        QTest::newRow("text out of place") << QByteArray("{\"command\":\"quit\",\"text\":\"now\"}\n");
        QTest::newRow("bytes") << QByteArray("\0\xff\xfe\x01\n", 5);
        QTest::newRow("too long") << QByteArray("{\"command\":\"ask\",\"text\":\"") + QByteArray(100000, 'a') + "\"}\n";
        QTest::newRow("no end") << QByteArray(65536, 'a');
    }
    void withstandsNonsense() {
        QFETCH(QByteArray, message);
        Cli cli;
        QVERIFY(cli.listen());
        QSignalSpy received(&cli, &Cli::received);
        QLocalSocket client;
        client.connectToServer(socket());
        client.write(message);
        QTRY_VERIFY(client.canReadLine());
        QCOMPARE(QJsonDocument::fromJson(client.readLine()).object().value("ok"), QJsonValue(false));
        QCOMPARE(received.size(), 0);
        QCOMPARE(omargo({"toggle"}).code, 0);
        QTRY_COMPARE(received.size(), 1);
    }

    void takesOneLinePerConnection() {
        Cli cli;
        QVERIFY(cli.listen());
        QSignalSpy received(&cli, &Cli::received);
        QLocalSocket idle, client;
        idle.connectToServer(socket()); // Says nothing, and is in nobody's way.
        client.connectToServer(socket());
        client.write("{\"command\":");
        client.flush();
        QTest::qWait(30);
        QCOMPARE(received.size(), 0);
        client.write("\"toggle\"}\n{\"command\":\"quit\"}\n");
        QTRY_COMPARE(client.state(), QLocalSocket::UnconnectedState);
        QCOMPARE(client.readAll(), "{\"ok\":true}\n");
        QCOMPARE(received.size(), 1);
        QCOMPARE(received[0][0].value<Cli::Command>().name, "toggle");
    }

    // The icon in the bar.
    void aWatcherHearsOfEveryChange() {
        Cli cli;
        QVERIFY(cli.listen());
        QString state = "hidden";
        cli.setWatched([&] { return QJsonObject{{"state", state}}; });
        QSignalSpy received(&cli, &Cli::received), watchers(&cli, &Cli::watchersChanged);
        cli.tellWatchers(); // Nobody there yet.
        QLocalSocket one, other;
        const auto next = [](QLocalSocket &from) {
            return QTest::qWaitFor([&] { return from.canReadLine(); }, 2000)
                ? QJsonDocument::fromJson(from.readLine())["state"].toString() : QString("nothing");
        };
        one.connectToServer(socket());
        // A click may come right behind it.
        one.write("{\"command\":\"watch\"}\n{\"command\":\"listen\"}\n");
        QCOMPARE(next(one), QString("hidden"));
        QTRY_COMPARE(received.size(), 1);
        QCOMPARE(received[0][0].value<Cli::Command>().name, QString("listen"));
        other.connectToServer(socket());
        other.write("{\"command\":\"watch\"}\n");
        QCOMPARE(next(other), QString("hidden"));
        QCOMPARE(cli.watchers(), 2);

        state = "hearing";
        cli.tellWatchers();
        QCOMPARE(next(one), state);
        QCOMPARE(next(other), state);
        // Only what is new.
        cli.tellWatchers();
        QTest::qWait(30);
        QVERIFY(!one.canReadLine());

        // Its clicks, and nothing it has no business with.
        one.write("{\"command\":\"stop\"}\nnonsense\n{\"command\":\"confirm\"}\n{\"command\":\"ask\",\"text\":\"x\"}\n{\"command\":\"toggle\"}\n");
        QTRY_COMPARE(received.size(), 3);
        QCOMPARE(received[1][0].value<Cli::Command>().name, QString("stop"));
        QCOMPARE(received[2][0].value<Cli::Command>().name, QString("toggle"));
        QCOMPARE(one.state(), QLocalSocket::ConnectedState);

        // The bar is hidden, or a film lies over it.
        one.write("{\"command\":\"unseen\"}\n");
        QTRY_COMPARE(cli.watchers(), 1);
        one.write("{\"command\":\"unseen\"}\n{\"command\":\"seen\"}\n");
        QTRY_COMPARE(cli.watchers(), 2);
        QCOMPARE(received.size(), 3);
        one.write("{\"command\":\"unseen\"}\n");
        QTRY_COMPARE(cli.watchers(), 1);
        other.abort();
        QTRY_COMPARE(cli.watchers(), 0);
        one.write("{\"command\":\"seen\"}\n");
        QTRY_COMPARE(cli.watchers(), 1);
        // A new one hears it all, also when nothing changed since the last was told.
        QLocalSocket third;
        third.connectToServer(socket());
        third.write("{\"command\":\"watch\"}\n");
        QCOMPARE(next(third), state);
        state = "hidden";
        cli.tellWatchers();
        QCOMPARE(next(third), state);
        third.abort();
        QTRY_COMPARE(cli.watchers(), 1);
        QCOMPARE(watchers.size(), 10);
        one.write(QByteArray(70000, 'a'));
        QTRY_COMPARE(one.state(), QLocalSocket::UnconnectedState);
        QTRY_COMPARE(cli.watchers(), 0);
    }

    // Quitting with the icon there: its connection ends when the rest is gone.
    void quitsWhileWatched() {
        QLocalSocket one;
        {
            Cli cli;
            QVERIFY(cli.listen());
            one.connectToServer(socket());
            one.write("{\"command\":\"watch\"}\n{\"command\":\"unseen\"}\n");
            QTRY_VERIFY(one.canReadLine());
        }
        QTRY_COMPARE(one.state(), QLocalSocket::UnconnectedState);
    }

    // Other connections don't stay open for nothing.
    void aWatcherStays() {
        Cli cli;
        QVERIFY(cli.listen());
        QLocalSocket idle, watcher;
        idle.connectToServer(socket());
        watcher.connectToServer(socket());
        watcher.write("{\"command\":\"watch\"}\n");
        QTest::qWait(5300);
        QCOMPARE(idle.state(), QLocalSocket::UnconnectedState);
        QCOMPARE(watcher.state(), QLocalSocket::ConnectedState);
    }

    // As main() does it: a process of its own, with no application yet.
    void needsNoApplication() {
        const auto run = [](const QStringList &arguments) {
            QProcess process;
            process.start(QCoreApplication::applicationFilePath(), QStringList{"--cli"} + arguments);
            while (process.state() != QProcess::NotRunning)
                QTest::qWait(1);
            return std::make_tuple(process.exitCode(), process.readAllStandardOutput(), process.readAllStandardError());
        };
        QCOMPARE(run({}), std::make_tuple(42, QByteArray(), QByteArray()));
        QCOMPARE(run({"toggle"}),
                 std::make_tuple(1, QByteArray(), QByteArray("Omargo isn't running. Start it with: omargo\n")));
        Cli cli;
        QVERIFY(cli.listen());
        QCOMPARE(run({"toggle"}), std::make_tuple(0, QByteArray(), QByteArray()));
        QCOMPARE(run({"status"}), std::make_tuple(0, QByteArray("Omargo is running.\n"), QByteArray()));
        QCOMPARE(std::get<0>(run({"--help"})), 0);
    }

    void isQuick() {
        Cli cli;
        QVERIFY(cli.listen());
        // Another process, so that this one can be the running Omargo.
        QProcess process;
        process.start(QCoreApplication::applicationFilePath(), {"--time"});
        while (process.state() != QProcess::NotRunning)
            QTest::qWait(1);
        const double milliseconds = process.readAllStandardOutput().toDouble();
        qInfo("omargo toggle takes %.3f ms", milliseconds);
        QVERIFY(milliseconds > 0 && milliseconds < 15);
    }

private:
    QString socket() const { return m_directory->filePath("omargo.sock"); }

    std::unique_ptr<QTemporaryDir> m_directory;
    QByteArray m_before;
};

// This program is also the other Omargo that some of the tests need.
int main(int argc, char *argv[]) {
    const QByteArray role = argc > 1 ? argv[1] : "";
    QTextStream out(stdout), err(stderr);
    if (role == "--cli") {
        QStringList arguments{"omargo"};
        for (int i = 2; i < argc; ++i)
            arguments << QString::fromLocal8Bit(argv[i]);
        return Cli::run(arguments, out, err).value_or(42);
    }
    if (role == "--time") {
        QList<qint64> times;
        for (int i = 0; i < 51; ++i) {
            QElapsedTimer timer;
            timer.start();
            if (Cli::run({"omargo", "toggle"}, out, err) != 0)
                return 1;
            times << timer.nsecsElapsed();
        }
        std::sort(times.begin(), times.end());
        out << times[25] / 1e6;
        return 0;
    }

    QCoreApplication app(argc, argv);
    if (role == "--serve") {
        Cli cli;
        out << (cli.listen() ? "listening\n" : "refused\n");
        out.flush();
        return app.exec();
    }
    CliTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "cli_tests.moc"
