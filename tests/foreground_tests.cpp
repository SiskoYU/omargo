#include <QTemporaryDir>
#include <QtTest>

#include <poll.h>
#include <pty.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <random>

#include "commandline.h"
#include "fakes.h"
#include "foreground.h"
#include "gate.h"
#include "input.h"
#include "lookout.h"

namespace {

// A real bash in a terminal that this test is, with nothing of the user's own.
class Bash {
public:
    // More: what else is in its settings.
    explicit Bash(const QByteArray &more = {}, const QByteArray &keys = "\"\\e[A\": history-search-backward\n\"\\e[B\": history-search-forward\n") {
        write("keys", keys);
        write("rc", "PS1='$ '\nHISTFILE=/dev/null\nset -o history\nshopt -s cmdhist lithist\nhistory -c\nhistory -s 'echo first'\n"
                    "history -s $'for i in 1 2\\ndo echo $i\\ndone'\nhistory -s 'echo second'\n"
                    "show() { printf '<<%s>>' \"${READLINE_LINE//$'\\n'/~}\"; }\nfor map in emacs vi-insert vi-command; do bind -m $map -x '\"\\C-xq\": show'; done\n" + more + "\necho ready\n");
        const QByteArray home = folder.path().toUtf8(), rc = folder.filePath("rc").toUtf8(), inputrc = folder.filePath("keys").toUtf8();
        pid = forkpty(&fd, nullptr, nullptr, nullptr);
        if (pid == 0) {
            setenv("HOME", home.constData(), 1);
            setenv("INPUTRC", inputrc.constData(), 1);
            setenv("TERM", "dumb", 1);
            execl("/usr/bin/bash", "bash", "--noprofile", "--rcfile", rc.constData(), "-i", nullptr);
            _exit(1);
        }
        QVERIFY(waitFor("ready"));
        // Up and running once it answers.
        while (line() == "(no answer)" && !QTest::currentTestFailed())
            QTest::qWait(20);
    }
    ~Bash() {
        ::close(fd);
        ::kill(pid, SIGKILL);
        ::waitpid(pid, nullptr, 0);
    }
    void send(const QByteArray &keys) { QCOMPARE(::write(fd, keys.constData(), keys.size()), ssize_t(keys.size())); }
    bool waitFor(const QByteArray &words, int most = 5000) {
        QDeadlineTimer limit(most);
        while (!said.contains(words) && !limit.hasExpired())
            read(20);
        const bool there = said.contains(words);
        said = said.mid(there ? said.indexOf(words) + words.size() : said.size());
        return there;
    }
    // What is on its line, asked of bash itself.
    QString line() {
        read(30);
        said.clear();
        send("\x18q");
        QDeadlineTimer limit(2000);
        while (!said.contains(">>") && !limit.hasExpired())
            read(20);
        const qsizetype from = said.indexOf("<<");
        return from < 0 ? "(no answer)" : QString::fromUtf8(said.mid(from + 2, said.indexOf(">>", from) - from - 2));
    }
    pid_t pid = 0;

private:
    void read(int most) {
        pollfd ready{fd, POLLIN, 0};
        char block[4096];
        if (poll(&ready, 1, most) > 0)
            if (const ssize_t size = ::read(fd, block, sizeof block); size > 0)
                said += QByteArray(block, size);
    }
    void write(const char *name, const QByteArray &text) {
        QFile file(folder.filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(text);
    }
    QTemporaryDir folder;
    QByteArray said;
    int fd = -1;
};

Action key(const char *keys) {
    Action action;
    action.type = Action::Key;
    action.keys = Input::parseCombination(keys);
    action.amount = 1;
    return action;
}

} // namespace

class ForegroundTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        if (!QFile::exists("/usr/bin/bash"))
            QSKIP("bash isn't here to try it with");
    }

    void followsACommand() {
        Bash bash;
        const qint64 here = QCoreApplication::applicationPid();
        QTRY_VERIFY(Foreground::atBashPrompt(here));
        QVERIFY(!Foreground::busy(here).isValid());
        bash.send("sleep 0.4\r");
        QTRY_VERIFY(Foreground::busy(here).isValid());
        Foreground::Shell shell = Foreground::busy(here);
        QCOMPARE(shell.pid, qint64(bash.pid));
        QVERIFY(!Foreground::isBack(&shell));
        QVERIFY(!Foreground::atBashPrompt(here));
        QTRY_VERIFY(Foreground::isBack(&shell));
        QVERIFY(Foreground::atBashPrompt(here));
        QVERIFY(!Foreground::atBashPrompt(0));
        QVERIFY(!Foreground::atBashPrompt(bash.pid));
    }

    void aShellThatIsGoneIsBack() {
        Foreground::Shell shell;
        {
            Bash bash;
            bash.send("sleep 5\r");
            QTRY_VERIFY(Foreground::busy(QCoreApplication::applicationPid()).isValid());
            shell = Foreground::busy(QCoreApplication::applicationPid());
        }
        QVERIFY(Foreground::isBack(&shell));
        // Another program that got its number.
        Foreground::Shell other{QCoreApplication::applicationPid(), 1};
        QVERIFY(Foreground::isBack(&other));
    }

    // Between the two the shell has the terminal back for a moment.
    void notBetweenTwoCommands() {
        FakeHyprland desktop;
        Hyprland hyprland(desktop.directory.path());
        Bash bash;
        QTRY_VERIFY(Foreground::atBashPrompt(QCoreApplication::applicationPid()));
        QElapsedTimer since;
        since.start();
        bash.send("sleep 0.3; sleep 0.3; sleep 0.3\r");
        Lookout::Order order;
        QTRY_VERIFY((order.shell = Foreground::busy(QCoreApplication::applicationPid())).isValid());
        order.window = hyprland.windows().value(0);
        int ended = 0;
        Lookout lookout(&hyprland, nullptr, [](const Window &) { return true; }, 5);
        lookout.start(order, [&](const Lookout::Sight &sight) { ended += sight.what == Lookout::Sight::Ended; });
        QTRY_COMPARE(ended, 1);
        QVERIFY(since.elapsed() >= 900);
    }

    // At its prompt again, but what it ran isn't over.
    void aStoppedCommandIsntOver() {
        Bash bash;
        const qint64 here = QCoreApplication::applicationPid();
        QTRY_VERIFY(Foreground::atBashPrompt(here));
        bash.send("sleep 1.6\r");
        Foreground::Shell shell;
        QTRY_VERIFY((shell = Foreground::busy(here)).isValid());
        QVERIFY(!Foreground::isBack(&shell));
        bash.send("\x1a");
        QTRY_VERIFY(Foreground::atBashPrompt(here));
        QTest::qWait(60);
        QVERIFY(!Foreground::isBack(&shell));
        bash.send("bg\r");
        QTest::qWait(60);
        QVERIFY(!Foreground::isBack(&shell));
        // Nor when something else has come and gone since.
        bash.send("sleep 0.3\r");
        for (int i = 0; i < 25; ++i) {
            QVERIFY(!Foreground::isBack(&shell));
            QTest::qWait(20);
        }
        QTRY_VERIFY(Foreground::isBack(&shell));
    }

    // A shell in the shell: it is about what that one runs.
    void aShellInTheShell() {
        Bash bash;
        const qint64 here = QCoreApplication::applicationPid();
        QTRY_VERIFY(Foreground::atBashPrompt(here));
        bash.send("PS1='$ ' bash --norc --noprofile -i\r");
        QTRY_VERIFY(!Foreground::atBashPrompt(here));
        QTest::qWait(200);
        // Which waits for a command itself.
        QTRY_VERIFY(!Foreground::busy(here).isValid());
        bash.send("sleep 0.5\r");
        Foreground::Shell shell;
        QTRY_VERIFY((shell = Foreground::busy(here)).isValid());
        QVERIFY(shell.pid != qint64(bash.pid));
        QVERIFY(!Foreground::isBack(&shell));
        QTRY_VERIFY(Foreground::isBack(&shell));
    }

    // One with a file to work through isn't one that waits for the user, also when
    // what it runs is in a group of its own.
    void aScriptIsACommand() {
        QTemporaryDir folder;
        QFile script(folder.path() + "/build.sh");
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write("timeout 5 sleep 0.6\n");
        script.close();
        for (const QString &how : {"bash " + script.fileName(), QString("bash -c 'timeout 5 sleep 0.6; true'"), QString("bash -c 'read -t 0.6 line; true'")}) {
            Bash bash;
            const qint64 here = QCoreApplication::applicationPid();
            QTRY_VERIFY(Foreground::atBashPrompt(here));
            bash.send(how.toUtf8() + "\r");
            QTRY_VERIFY(!Foreground::atBashPrompt(here));
            QTest::qWait(150);
            Foreground::Shell shell = Foreground::busy(here);
            QVERIFY2(shell.isValid(), qPrintable(how));
            QVERIFY(!Foreground::isBack(&shell));
            QTRY_VERIFY(Foreground::isBack(&shell));
        }
    }

    // Many short ones after each other are one thing to wait for.
    void aLoopOfShortCommands() {
        FakeHyprland desktop;
        Hyprland hyprland(desktop.directory.path());
        Bash bash;
        QTRY_VERIFY(Foreground::atBashPrompt(QCoreApplication::applicationPid()));
        QElapsedTimer since;
        since.start();
        bash.send("for i in $(seq 40); do sleep 0.02; done\r");
        Lookout::Order order;
        // Once is enough: between two of them nothing runs for a moment.
        QTRY_VERIFY(order.shell.isValid() || (order.shell = Foreground::busy(QCoreApplication::applicationPid())).isValid());
        order.window = hyprland.windows().value(0);
        int ended = 0;
        Lookout lookout(&hyprland, nullptr, [](const Window &) { return true; }, 5);
        lookout.start(order, [&](const Lookout::Sight &sight) { ended += sight.what == Lookout::Sight::Ended; });
        QTRY_COMPARE(ended, 1);
        QVERIFY2(since.elapsed() >= 800, qPrintable(QString::number(since.elapsed())));
    }

    // Two terminals in one program: which of them it is about, nobody can tell.
    void twoAtOnce() {
        const qint64 here = QCoreApplication::applicationPid();
        Bash one, other;
        QTRY_VERIFY(Foreground::atBashPrompt(here));
        one.send("sleep 5\r");
        QTRY_VERIFY(!Foreground::atBashPrompt(here));
        QVERIFY(Foreground::busy(here).isValid());
        other.send("sleep 5\r");
        QTRY_VERIFY(!Foreground::busy(here).isValid());
    }

    // As a program that searches the history does when a key opens it.
    void aKeyThatRunsSomething() {
        Bash bash("bind -x '\"\\e[A\": sleep 0.5'");
        QTRY_VERIFY(Foreground::atBashPrompt(QCoreApplication::applicationPid()));
        bash.send("\x1b[A");
        QTRY_VERIFY(!Foreground::atBashPrompt(QCoreApplication::applicationPid()));
        QTRY_VERIFY(Foreground::atBashPrompt(QCoreApplication::applicationPid()));
    }

    // Whatever keys go in: a line that Omargo takes for empty is empty, or what
    // it judges isn't all that runs.
    void emptyIsEmpty_data() {
        QTest::addColumn<QByteArray>("keys");
        QTest::newRow("as Omarchy has it") << QByteArray("\"\\e[A\": history-search-backward\n\"\\e[B\": history-search-forward\nTAB: menu-complete\nset show-all-if-ambiguous on\n");
        QTest::newRow("as it comes") << QByteArray();
        QTest::newRow("vi") << QByteArray("set editing-mode vi\n");
    }
    void emptyIsEmpty() {
        QFETCH(QByteArray, keys);
        struct Press {
            const char *name;
            QByteArray sent;
        };
        const QList<Press> presses{{"Up", "\x1b[A"}, {"Down", "\x1b[B"}, {"Ctrl+U", "\x15"}, {"Ctrl+U", "\x15"}, {"Up", "\x1b[A"}, {"Ctrl+P", "\x10"}, {"Left", "\x1b[D"}, {"Home", "\x1b[H"},
                                   {"End", "\x1b[F"}, {"BackSpace", "\x7f"}, {"=ec", "ec"}, {"= x", " x"}, {"Ctrl+A", "\x01"}, {"Ctrl+E", "\x05"}, {"Ctrl+K", "\x0b"}, {"Ctrl+W", "\x17"}};
        std::mt19937 random(20261228);
        int empty = 0;
        for (int round = 0; round < 60; ++round) {
            // Its own each time, so nothing of an earlier round is left in it.
            Bash bash({}, keys);
            QString line;
            QStringList did;
            // Those that matter are short, and the ones from the report come first.
            const QList<int> first = round == 0 ? QList<int>{0, 2} : round == 1 ? QList<int>{10, 0, 2} : round == 2 ? QList<int>{0, 0, 11, 2} : round == 3 ? QList<int>{0, 0, 9, 0, 2} : round == 4 ? QList<int>{5, 0, 2} : QList<int>();
            const int count = first.isEmpty() ? 2 + int(random() % 4) : int(first.size());
            for (int i = 0; i < count; ++i) {
                // Half of them end with the key it is about.
                const int any = i == count - 1 && round % 2 ? 2 : int(random() % (round % 3 ? 11 : presses.size()));
                const Press &press = presses[first.isEmpty() ? any : first[i]];
                Action action = key(press.name);
                if (press.name[0] == '=') {
                    action = {};
                    action.type = Action::Type_;
                    action.text = press.name + 1;
                }
                bash.send(press.sent);
                QTest::qWait(12);
                line = Gate::typedAfter(line, action, Gate::Bash);
                did << press.name;
            }
            const QString really = bash.line();
            QVERIFY2(really != "(no answer)", qPrintable(did.join(", ")));
            if (line.isEmpty()) {
                ++empty;
                QVERIFY2(really.isEmpty(), qPrintable(did.join(", ") + " leaves \"" + really + '"'));
            } else if (!line.contains(QChar(CommandLine::unknown))) {
                QCOMPARE(really, line);
            }
            if (round == 0 || round == 2)
                QVERIFY2(line.isEmpty(), qPrintable(did.join(", ")));
            if (round == 1 || round == 3 || round == 4)
                QVERIFY(!line.isEmpty());
        }
        QVERIFY2(empty >= 10, qPrintable(QString::number(empty)));
    }
};

QTEST_GUILESS_MAIN(ForegroundTests)
#include "foreground_tests.moc"
