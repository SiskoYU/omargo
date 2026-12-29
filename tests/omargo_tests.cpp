// The theme, the language, the settings on disk and starting at login.

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QTemporaryDir>
#include <QtTest>

#include "autostart.h"
#include "english.h"
#include "learned.h"
#include "settings.h"
#include "theme.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

QByteArray read(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

int lines(const QString &path) { return int(read(path).count('\n')); }

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

} // namespace

class OmargoTests : public QObject {
    Q_OBJECT

private slots:
    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void countedTextsHaveBothForms() {
        const QString sources = SOURCE_DIRECTORY "/src";
        QStringList problems, counted;
        const QMap<QString, bool> used = translatables(sources, &problems);
        for (auto text = used.begin(); text != used.end(); ++text)
            if (text.value())
                counted << text.key();
        QCOMPARE(QJsonDocument::fromJson(read(sources + "/plurals.json")).object().keys(), counted);
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void onlyOneIsSingular() {
        const English english;
        const QJsonObject plurals = QJsonDocument::fromJson(read(SOURCE_DIRECTORY "/src/plurals.json")).object();
        for (const QString &text : plurals.keys()) {
            QCOMPARE(english.translate("", text.toUtf8(), nullptr, 1), plurals.value(text).toString());
            QVERIFY(english.translate("", text.toUtf8(), nullptr, 2).isNull());
        }
        QCOMPARE(English::locale().language(), QLocale::English);
    }

    void settingsSurviveARestart() {
        QTemporaryDir dir;
        const QString file = dir.path() + "/omargo/settings.json";
        {
            Settings settings(file);
            QCOMPARE(settings.confirm(), QString("risky"));
            QCOMPARE(settings.shortcut(), QString("SUPER + ALT + O"));
            QVERIFY(!settings.privateApps().isEmpty() && !settings.consented("openai"));
            settings.setSpeed("calm");
            settings.setConsented("openai", true);
            settings.setProviderOption("ollama", "model", "small");
        }
        const Settings settings(file);
        QCOMPARE(settings.speed(), QString("calm"));
        QVERIFY(settings.consented("openai") && !settings.consented("anthropic"));
        QCOMPARE(settings.providerOption("ollama", "model"), QString("small"));
        // Nobody else on this PC needs to know.
        QCOMPARE(QFile::permissions(file) & (QFile::ReadGroup | QFile::ReadOther), QFile::Permissions());
    }

    void aFileWithAMistakeIsKept() {
        QTemporaryDir directory;
        const QString path = directory.path() + "/settings.json";
        const QByteArray text = "{\"privateApps\": [\"diary\"],, \"keepLog\": false}";
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write(text) == text.size());
        file.close();
        {
            Settings settings(path);
            QCOMPARE(settings.setAside(), path + ".broken");
            settings.setStartAtLogin(true);
        }
        QFile kept(path + ".broken");
        QVERIFY(kept.open(QIODevice::ReadOnly));
        QCOMPARE(kept.readAll(), text);
        QVERIFY(Settings(path).setAside().isEmpty() && Settings(path).startAtLogin());
        // A new one has nothing to set aside.
        QVERIFY(Settings(directory.path() + "/none.json").setAside().isEmpty());
    }

    void aSecondMistakeKeepsTheFirst() {
        QTemporaryDir directory;
        const QString path = directory.path() + "/settings.json";
        for (const char *text : {"{\"first\": 1,, }", "{\"second\": 2,, }", "{\"third\": 3,, }"}) {
            QVERIFY(write(path, text));
            Settings settings(path);
            QCOMPARE(read(settings.setAside()), QByteArray(text));
            settings.setStartAtLogin(true);
        }
        QCOMPARE(read(path + ".broken"), QByteArray("{\"first\": 1,, }"));
        QCOMPARE(QDir(directory.path()).entryList(QDir::Files).size(), 4);
    }

    // Without a copy, writing would be the end of the only one there is.
    void aMistakeThatStaysIsNotWrittenOver_data() {
        QTest::addColumn<bool>("readable");
        QTest::newRow("with a mistake") << true;
        QTest::newRow("that nobody may read") << false;
    }
    void aMistakeThatStaysIsNotWrittenOver() {
        QFETCH(bool, readable);
        QTemporaryDir directory;
        const QString folder = directory.path() + "/omargo", path = folder + "/settings.json";
        QDir().mkpath(folder);
        const QByteArray text = readable ? "{\"keepLog\": false,, }" : "{\"keepLog\": false}";
        QVERIFY(write(path, text));
        if (!readable)
            QVERIFY(QFile::setPermissions(path, QFile::Permissions()));
        QVERIFY(QFile::setPermissions(folder, QFile::ReadOwner | QFile::ExeOwner));
        if (QFile probe(folder + "/probe"); probe.open(QIODevice::WriteOnly))
            QSKIP("whoever runs this may write everywhere");
        QStringList said;
        {
            Settings settings(path);
            QCOMPARE(settings.setAside(), path);
            connect(&settings, &Settings::saveFailed, this, [&](const QString &why) { said << why; });
            // Someone makes the folder right again, but not the file.
            QVERIFY(QFile::setPermissions(folder, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
            settings.setStartAtLogin(true);
            settings.save();
        }
        QVERIFY(QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner));
        QCOMPARE(read(path), text);
        QVERIFY2(said.value(0).contains("couldn't be set aside"), qPrintable(said.join('|')));
    }

    // The warning about it goes away with what it was about.
    void itIsSaidWhenSavingWorksAgain() {
        QTemporaryDir directory;
        Settings settings(directory.path() + "/settings.json");
        QSignalSpy failed(&settings, &Settings::saveFailed);
        settings.save();
        QCOMPARE(failed.size(), 0);
        QVERIFY(QFile::setPermissions(directory.path(), QFile::ReadOwner | QFile::ExeOwner));
        if (QFile probe(directory.path() + "/probe"); probe.open(QIODevice::WriteOnly))
            QSKIP("whoever runs this may write everywhere");
        settings.save();
        QVERIFY(QFile::setPermissions(directory.path(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(failed.size() == 1 && !failed[0][0].toString().isEmpty());
        settings.save();
        QVERIFY(failed.size() == 2 && failed[1][0].toString().isEmpty());
        settings.save();
        QCOMPARE(failed.size(), 2);
    }

    void namesAreLearned() {
        QTemporaryDir directory;
        const QString path = directory.path() + "/omargo/learned.json";
        {
            Learned learned(path);
            QVERIFY(learned.find("the notes").isEmpty());
            QVERIFY(learned.learn("The Notes", "obsidian.desktop"));
            // One name, with whatever is in front of it.
            for (const char *said : {"the notes", "notes", "my notes", "de  notes"})
                QCOMPARE(learned.find(said), QString("obsidian.desktop"));
            QVERIFY(learned.find("the note").isEmpty());
            // A website has to come out the same twice in a row.
            QVERIFY(!learned.learn("my bank", "https://bank.example/login"));
            QVERIFY(learned.find("my bank").isEmpty());
            QVERIFY(!learned.learn("my bank", "https://other.example/"));
            QVERIFY(!learned.learn("my bank", "https://bank.example/login"));
            QVERIFY(learned.learn("my bank", "https://bank.example/login"));
            QCOMPARE(learned.names().size(), 2);
        }
        QCOMPARE(QFile::permissions(path) & (QFile::ReadGroup | QFile::ReadOther), QFile::Permissions());
        Learned learned(path);
        QCOMPARE(learned.find("notes"), QString("obsidian.desktop"));
        QCOMPARE(learned.find("my bank"), QString("https://bank.example/login"));
        learned.setEnabled(false);
        QVERIFY(learned.find("notes").isEmpty() && !learned.learn("mail", "mail.desktop"));
        learned.setEnabled(true);
        learned.forget("My Notes");
        QVERIFY(learned.find("notes").isEmpty());
        // Seen once is kept too, and goes like the rest.
        learned.clear();
        QVERIFY(!learned.any() && !learned.learn("my bank", "https://bank.example/login"));
        QVERIFY(learned.names().isEmpty() && learned.any());
        learned.clear();
        QVERIFY(!Learned(path).any());
    }

    void onlyWhatLastsIsLearned_data() {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("opens");
        const char *app = "a.desktop";
        for (const char *name : {"the latest invoice", "this page", "that link", "de laatste factuur", "deze pagina", "notes and write hello", "x",
                                 "the thing with the green icon that you showed me before", "mail, please"})
            QTest::newRow(name) << name << app;
        for (const char *opens : {"", "/etc/passwd", "/nonexistent", "../x/a.desktop", "https://example.org/?session=1", "https://me:secret@example.org/",
                                  "https://example.org/#here", "file:///etc", "javascript:alert(1)", "rm -rf ~"})
            QTest::newRow(qPrintable(QString("to ") + opens)) << "the notes" << opens;
    }
    void onlyWhatLastsIsLearned() {
        QFETCH(QString, name);
        QFETCH(QString, opens);
        QTemporaryDir directory;
        Learned learned(directory.path() + "/learned.json");
        learned.learn(name, opens);
        learned.learn(name, opens);
        QVERIFY(learned.find(name).isEmpty());
        // Nor is it believed when it is in the file.
        QFile file(directory.path() + "/other.json");
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QJsonDocument(QJsonObject{{name, QJsonObject{{"opens", opens}, {"times", 9}}}}).toJson());
        file.close();
        // A folder may be on a disk that isn't there yet; what opens it looks.
        if (!opens.startsWith('/'))
            QVERIFY(Learned(file.fileName()).find(name).isEmpty());
    }

    void brokenSettingsAreTheDefaults() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/settings.json", "{\"confirm\": \"never\", \"speed\": 7, oops"));
        const Settings settings(dir.path() + "/settings.json");
        QCOMPARE(settings.confirm(), QString("risky"));
        QCOMPARE(settings.speed(), QString("balanced"));
        // A good file with a choice that doesn't exist, next to one that does.
        QVERIFY(write(dir.path() + "/other.json", "{\"confirm\": \"never\", \"speed\": \"fast\", \"view\": 7}"));
        const Settings other(dir.path() + "/other.json");
        QCOMPARE(other.confirm(), QString("risky"));
        QCOMPARE(other.speed(), QString("fast"));
        QCOMPARE(other.view(), QString("screen"));
    }

    void startsAtLoginOnlyWhenAsked() {
        QTemporaryDir dir;
        const Autostart autostart(dir.path() + "/autostart", "/opt/bin/omargo");
        QVERIFY(!autostart.enabled());
        QVERIFY(autostart.set(false));
        QVERIFY(autostart.set(true) && autostart.enabled());
        QVERIFY(read(dir.path() + "/autostart/omargo.desktop").contains("Exec=/opt/bin/omargo start --hidden\n"));
        QVERIFY(autostart.set(false) && !autostart.enabled());
        // Another program can switch it off in the file itself.
        QVERIFY(write(dir.path() + "/autostart/omargo.desktop", "[Desktop Entry]\nType=Application\nExec=omargo start --hidden\nHidden = true\n"));
        QVERIFY(!autostart.enabled());
        QVERIFY(autostart.set(true) && autostart.enabled());
        QVERIFY(!read(dir.path() + "/autostart/omargo.desktop").contains("Hidden"));
    }

    // At login ~/.local/bin is not in the PATH yet, so the file says where the program is,
    // and one from before it did is put right. What somebody made of it themselves stays.
    void theStartAtLoginFindsTheProgram() {
        QTemporaryDir dir;
        const QString file = dir.path() + "/autostart/omargo.desktop";
        const auto entry = [](const QByteArray &exec) {
            return "[Desktop Entry]\nType=Application\nName=Omargo\nIcon=omargo\nExec=" + exec + " start --hidden\nNoDisplay=true\n";
        };
        const Autostart autostart(dir.path() + "/autostart", "/home/a b/50% $x/omargo");
        QVERIFY(autostart.set(true));
        const QByteArray right = entry("\"/home/a b/50%% \\\\$x/omargo\"");
        QCOMPARE(read(file), right);
        for (const QByteArray &before : {entry("omargo"), entry("/usr/bin/omargo"), entry("\"/home/a c/omargo\"")}) {
            QVERIFY(write(file, before));
            Settings settings(dir.path() + "/settings.json");
            autostart.follow(&settings);
            QCOMPARE(read(file), right);
            QVERIFY(settings.startAtLogin());
        }
        for (const QByteArray &other : {entry("omargo") + "Hidden=true\n", entry("env A=1 omargo-mine"), QByteArray("[Desktop Entry]\nExec=omargo start --hidden\n")}) {
            QVERIFY(write(file, other));
            Settings settings(dir.path() + "/settings.json");
            autostart.follow(&settings);
            QCOMPARE(read(file), other);
        }
        // Without a file there is none after it either.
        QVERIFY(QFile::remove(file));
        Settings settings(dir.path() + "/settings.json");
        autostart.follow(&settings);
        QVERIFY(!QFile::exists(file) && !settings.startAtLogin());
        // The one that is used says a place that is there.
        const Autostart real(dir.path() + "/real");
        QVERIFY(real.set(true));
        static const QRegularExpression exec("\nExec=\"?(/[^\"\n]*?)\"? start --hidden\n");
        const auto found = exec.match(QString::fromUtf8(read(dir.path() + "/real/omargo.desktop")));
        QVERIFY(found.hasMatch() && QFile::exists(found.captured(1)));
    }

    // Switched off elsewhere it stays off, whatever else is changed here.
    void anotherSettingLeavesTheStartAlone() {
        QTemporaryDir dir;
        const QString file = dir.path() + "/autostart/omargo.desktop";
        const QByteArray off = "[Desktop Entry]\nType=Application\nExec=omargo start --hidden\nHidden=true\n";
        const Autostart autostart(dir.path() + "/autostart");
        QVERIFY(autostart.set(true));
        Settings settings(dir.path() + "/settings.json");
        autostart.follow(&settings);
        QVERIFY(settings.startAtLogin());
        QVERIFY(write(file, off));
        settings.setKeepLog(!settings.keepLog());
        QCOMPARE(read(file), off);
        QVERIFY(!settings.startAtLogin());
        // The user's own word on it counts.
        settings.setStartAtLogin(true);
        QVERIFY(autostart.enabled() && settings.startAtLogin());
        settings.setStartAtLogin(false);
        QVERIFY(!QFile::exists(file));
        // And a switch that did nothing doesn't say it did.
        QVERIFY(QFile::setPermissions(dir.path() + "/autostart", QFile::ReadOwner | QFile::ExeOwner));
        if (QFile probe(dir.path() + "/autostart/probe"); probe.open(QIODevice::WriteOnly))
            QSKIP("whoever runs this may write everywhere");
        QSignalSpy failed(&settings, &Settings::saveFailed);
        settings.setStartAtLogin(true);
        QVERIFY(!settings.startAtLogin());
        QCOMPARE(failed.size(), 1);
        QVERIFY(QFile::setPermissions(dir.path() + "/autostart", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    }
};

QTEST_MAIN(OmargoTests)
#include "omargo_tests.moc"
