#include <QtTest>

#include "apps.h"
#include "binds.h"
#include "fakes.h"
#include "gate.h"
#include "hyprland.h"
#include "input.h"
#include "instant.h"
#include "recorder.h"

namespace {

void put(const QString &path, const QByteArray &text, bool runs = false) {
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    QVERIFY2(file.open(QIODevice::WriteOnly | QIODevice::Truncate), qPrintable(path));
    file.write(text);
    file.close();
    if (runs)
        file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
}

QByteArray entry(const QByteArray &name, const QByteArray &more = {}, const QByteArray &command = "true") {
    return "[Desktop Entry]\nType=Application\nName=" + name + "\nExec=" + command + "\n" + more;
}

QByteArray contents(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

Window window(const QString &address, const QString &appClass, const QString &title, int order) {
    Window window;
    window.address = address;
    window.appClass = appClass;
    window.title = title;
    window.geometry = QRect(100, 100, 800, 600);
    window.focusOrder = order;
    window.focused = order == 0;
    window.onScreen = true;
    return window;
}

// An action in one line, so that a table can say what it should be.
QString shown(const Instant::Command &command) {
    if (command.own == "setting")
        return "set " + command.setting + (command.setting == "mark" ? "" : " " + command.value);
    if (!command.own.isEmpty())
        return "own " + command.own + (command.actions.isEmpty() ? "" : " and more");
    QStringList all;
    for (const Action &action : command.actions) {
        switch (action.type) {
        case Action::Open: all << "open " + action.text; break;
        case Action::Focus: all << "focus " + action.window; break;
        case Action::CloseWindow: all << "close " + action.window; break;
        case Action::MoveWindow: all << "move " + action.window + " to " + action.text; break;
        case Action::Key: all << "key " + action.keys.join('+'); break;
        case Action::Scroll:
            all << QString("scroll %1 at %2,%3").arg(action.amount).arg(action.position.x()).arg(action.position.y());
            break;
        default: all << "something else"; break;
        }
    }
    return all.join(", ");
}

} // namespace

class InstantTests : public QObject {
    Q_OBJECT

private:
    std::unique_ptr<QTemporaryDir> m_dir;
    QString m_mine, m_shared, m_bin, m_log;
    QByteArray m_path;

    // The programs that would open something for real, replaced by ones that
    // only write down what they were asked. Nothing else is in PATH.
    void pretend(const QStringList &programs) {
        for (const QString &program : programs)
            put(m_bin + '/' + program, "#!/bin/sh\n{ printf '%s' \"${0##*/}\"; printf ' [%s]' \"$@\"; echo; } >> '" + m_log.toUtf8() + "'\n", true);
    }
    QString started() {
        [&] { QTRY_VERIFY(contents(m_log).endsWith('\n')); }();
        const QString line = QString::fromUtf8(contents(m_log)).trimmed().replace(m_bin + '/', QString()).replace(m_dir->path(), "DIR");
        QFile::remove(m_log);
        return line;
    }
    QStringList names(Apps &apps) {
        QStringList names;
        for (const App &app : apps.all())
            names << app.name;
        return names;
    }

private slots:
    void init() {
        m_dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_dir->isValid());
        m_mine = m_dir->filePath("mine/applications");
        m_shared = m_dir->filePath("shared/applications");
        m_bin = m_dir->filePath("bin");
        m_log = m_dir->filePath("log");
        QDir().mkpath(m_mine);
        QDir().mkpath(m_shared);
        QDir().mkpath(m_bin);
        m_path = qgetenv("PATH");
        qputenv("PATH", m_bin.toUtf8());
        qputenv("XDG_CURRENT_DESKTOP", "Hyprland");
        qputenv("XDG_CONFIG_HOME", m_dir->filePath("config").toUtf8());
        qputenv("XDG_CONFIG_DIRS", m_dir->filePath("no-config").toUtf8());
        QLocale::setDefault(QLocale("en_US"));
    }
    void cleanup() { qputenv("PATH", m_path); }

    void fillDesktop() {
        put(m_shared + "/firefox.desktop", entry("Firefox", "GenericName=Web Browser\nCategories=Network;WebBrowser;\n"));
        put(m_shared + "/com.example.Chrome.desktop", entry("Google Chrome", "StartupWMClass=google-chrome\nCategories=Network;WebBrowser;\n"));
        put(m_shared + "/omarchy-browser.desktop", entry("Browser", "Categories=Network;WebBrowser;\n"));
        put(m_shared + "/omarchy-terminal.desktop", entry("Terminal", "Categories=System;\n"));
        put(m_shared + "/foot.desktop", entry("Foot", "Categories=System;TerminalEmulator;\n"));
        put(m_shared + "/kitty.desktop", entry("kitty", "Categories=System;TerminalEmulator;\n"));
        put(m_shared + "/folio.desktop", entry("Files", "Categories=System;FileManager;\n"));
        put(m_shared + "/omacalc.desktop", entry("Calculator", "Name[nl]=Rekenmachine\nCategories=Utility;Calculator;\n"));
        put(m_shared + "/code.desktop", entry("Visual Studio Code", "StartupWMClass=Code\nCategories=Development;\n"));
        put(m_shared + "/writer.desktop", entry("LibreOffice Writer"));
        put(m_shared + "/calc.desktop", entry("LibreOffice Calc"));
        put(m_shared + "/disk-writer.desktop", entry("Disk Image Writer"));
        put(m_shared + "/org.telegram.desktop.desktop", entry("Telegram"));
        put(m_shared + "/unarchiver.desktop", entry("The Unarchiver"));
        put(m_shared + "/btop.desktop", entry("btop++", "Terminal=true\n", "btop --preset 1 %F"));
        put(m_dir->filePath("config/hyprland-mimeapps.list"), "[Default Applications]\nx-scheme-handler/https=omarchy-browser.desktop\n");
        put(m_dir->filePath("config/mimeapps.list"),
            "[Added Associations]\nx-scheme-handler/https=omarchy-browser.desktop\n\n"
            "[Default Applications]\nx-scheme-handler/https=gone.desktop;com.example.Chrome.desktop;\n");
    }

    void readsEntries() {
        put(m_shared + "/plain.desktop", "# a comment\n\n[Desktop Entry]\nType = Application\nName = Plain\\sName\nExec=plain\n"
                                         "Name[nl]=Gewoon\nName[de]=Einfach\nKeywords=one;two;\n[Desktop Action New]\nName=Other\n");
        put(m_shared + "/kde/thing.desktop", entry("Thing", "StartupWMClass=thingy\n"));
        put(m_shared + "/hidden.desktop", entry("Hidden", "Hidden=true\n"));
        put(m_shared + "/nodisplay.desktop", entry("No display", "NoDisplay=true\n"));
        put(m_shared + "/gnome.desktop", entry("Only Gnome", "OnlyShowIn=GNOME;Unity;\n"));
        put(m_shared + "/here.desktop", entry("Only here", "OnlyShowIn=GNOME;Hyprland;\n"));
        put(m_shared + "/nothere.desktop", entry("Not here", "NotShowIn=KDE;Hyprland;\n"));
        put(m_shared + "/gone.desktop", entry("Gone", "TryExec=not-installed\n"));
        put(m_shared + "/link.desktop", "[Desktop Entry]\nType=Link\nName=Link\nURL=https://example.com\n");
        put(m_shared + "/old.desktop.bak.1", entry("Backup"));
        put(m_shared + "/empty.desktop", "");
        put(m_shared + "/with space.desktop", entry("Spaced"));
        // The user's own come first: one is changed, one is taken away.
        put(m_shared + "/both.desktop", entry("Theirs"));
        put(m_mine + "/both.desktop", entry("Mine"));
        put(m_shared + "/removed.desktop", entry("Removed"));
        put(m_mine + "/removed.desktop", "[Desktop Entry]\nHidden=true\n");

        Apps apps({m_mine, m_shared, m_dir->filePath("missing")});
        QCOMPARE(names(apps), QStringList({"Mine", "Only here", "Plain Name", "Spaced", "Thing"}));
        QCOMPARE(apps.find("thing").id, QString("kde-thing.desktop"));
        QCOMPARE(apps.find("thing").windowClass, QString("thingy"));
        QCOMPARE(apps.find("spaced").windowClass, QString("with space"));
        QCOMPARE(apps.find("plain name").keywords, QStringList({"one", "two"}));

        QLocale::setDefault(QLocale("nl_NL"));
        QVERIFY(names(apps).contains("Gewoon"));
        QCOMPARE(apps.find("gewoon").plainName, QString("Plain Name"));
        QVERIFY(apps.find("plain name").isValid());

        put(m_bin + "/not-installed", "", true);
        put(m_mine + "/new.desktop", entry("New"));
        QVERIFY(names(apps).contains("New"));
        QVERIFY(names(apps).contains("Gone"));
        QFile::remove(m_mine + "/both.desktop");
        QVERIFY(names(apps).contains("Theirs"));
        put(m_shared + "/kde/second.desktop", entry("Second"));
        QVERIFY(names(apps).contains("Second"));
    }

    void looksWhereTheDesktopSays() {
        put(m_mine + "/a.desktop", entry("Alpha"));
        put(m_shared + "/b.desktop", entry("Beta"));
        qputenv("XDG_DATA_HOME", m_dir->filePath("mine").toUtf8());
        qputenv("XDG_DATA_DIRS", m_dir->filePath("shared").toUtf8() + "/:" + m_dir->filePath("shared").toUtf8());
        Apps apps;
        QCOMPARE(names(apps), QStringList({"Alpha", "Beta"}));
        qunsetenv("XDG_DATA_HOME");
        qunsetenv("XDG_DATA_DIRS");
    }

    void findsApps_data() {
        QTest::addColumn<QString>("said");
        QTest::addColumn<QString>("id");
        const auto row = [](const char *said, const char *id) { QTest::newRow(said) << said << id; };
        row("firefox", "firefox.desktop");
        row("Firefox", "firefox.desktop");
        row("FireFox app", "firefox.desktop");
        row("the firefox browser", "");
        row("fire fox", "firefox.desktop");
        row("chrome", "com.example.Chrome.desktop");
        row("google chrome", "com.example.Chrome.desktop");
        row("google-chrome", "com.example.Chrome.desktop");
        row("browser", "com.example.Chrome.desktop");
        row("de browser", "com.example.Chrome.desktop");
        row("my web browser", "com.example.Chrome.desktop");
        row("terminal", "omarchy-terminal.desktop");
        row("een terminal", "omarchy-terminal.desktop");
        row("foot", "foot.desktop");
        row("files", "folio.desktop");
        row("folio", "folio.desktop");
        row("bestanden", "folio.desktop");
        row("de verkenner", "folio.desktop");
        row("file manager", "folio.desktop");
        row("calculator", "omacalc.desktop");
        row("rekenmachine", "omacalc.desktop");
        row("de rekenmachine", "omacalc.desktop");
        row("visual studio code", "code.desktop");
        row("vs code", "code.desktop");
        row("VSCode", "code.desktop");
        row("code", "code.desktop");
        row("telegram", "org.telegram.desktop.desktop");
        row("the unarchiver", "unarchiver.desktop");
        row("unarchiver", "unarchiver.desktop");
        row("btop", "btop.desktop");
        // What people call them, whichever they have.
        row("Excel", "calc.desktop");
        row("microsoft excel", "calc.desktop");
        row("Xcel", "calc.desktop");
        row("Word", "writer.desktop");
        row("PowerPoint", "");
        // Two that fit, words that fit anything, and nothing at all.
        row("libreoffice", "");
        row("writer", "writer.desktop");
        row("libreoffice writer", "writer.desktop");
        row("image", "");
        row("disk", "");
        row("firefox and chrome", "");
        row("photoshop", "");
        row("", "");
        row("   ", "");
        row("the", "");
        row("...", "");
    }
    void findsApps() {
        fillDesktop();
        QFETCH(QString, said);
        QFETCH(QString, id);
        Apps apps({m_mine, m_shared});
        QCOMPARE(apps.find(said).id, id);
    }

    // For the speech model: only what means something on this PC.
    void knowsWhatTheyAreCalledOtherwise() {
        QCOMPARE(Apps({m_mine, m_shared}).calledOtherwise(), QStringList());
        fillDesktop();
        QCOMPARE(Apps({m_mine, m_shared}).calledOtherwise(), QStringList({"Excel", "Word"}));
    }

    void givesNothingForATie() {
        put(m_shared + "/a.desktop", entry("Notes", {}, "a-notes"));
        put(m_shared + "/b.desktop", entry("Notes", {}, "b-notes"));
        put(m_shared + "/one.desktop", entry("Player", {}, "/usr/bin/player %U"));
        put(m_shared + "/two.desktop", entry("Player", {}, "player"));
        put(m_shared + "/ff.desktop", entry("Firefox", "Categories=WebBrowser;\n", "firefox"));
        put(m_shared + "/cr.desktop", entry("Chromium", "Categories=WebBrowser;\n", "chromium"));
        Apps apps({m_shared});
        QVERIFY(!apps.find("notes").isValid());
        // One program that is there twice is not a tie.
        QVERIFY(apps.find("player").isValid());
        // No default is set, and there are two.
        QVERIFY(!apps.find("browser").isValid());
        QFile::remove(m_shared + "/cr.desktop");
        QCOMPARE(apps.find("browser").id, QString("ff.desktop"));
    }

    void isFast() {
        for (int i = 0; i < 400; ++i) {
            QByteArray names;
            for (int language = 0; language < 60; ++language)
                names += "Name[x" + QByteArray::number(language) + "]=Name " + QByteArray::number(i) + "\nComment[x" + QByteArray::number(language)
                    + "]=Something to read here\n";
            put(m_shared + QString("/app%1.desktop").arg(i), entry("Program number" + QByteArray::number(i), names));
        }
        Apps apps({m_mine, m_shared});
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(apps.all().size(), 400);
        const double first = timer.nsecsElapsed() / 1e6;
        timer.restart();
        for (int i = 0; i < 100; ++i)
            apps.all();
        const double again = timer.nsecsElapsed() / 1e8;
        timer.restart();
        for (int i = 0; i < 100; ++i)
            QVERIFY(apps.find("number7").isValid());
        qInfo("400 entries: %.1f ms the first time, %.3f ms after that, %.2f ms to find one", first, again, timer.nsecsElapsed() / 1e8);
        QVERIFY(first < 200);
        QVERIFY(again < 5);
    }

    void launchesLikeOmarchy() {
        fillDesktop();
        put(m_shared + "/with space.desktop", entry("Spaced", {}, "spaced"));
        put(m_shared + "/tricky.desktop", entry("Tricky", "Terminal=true\n", "\"my tool\" --say \"a \\\\\"b\\\\\" $HOME;ls\" --icon %i %% %u"));
        pretend({"uwsm-app", "gtk-launch", "omarchy-launch-tui", "xdg-open"});
        Apps apps({m_mine, m_shared});
        QString error;
        QVERIFY(apps.launch(apps.find("firefox"), &error));
        QCOMPARE(started(), QString("uwsm-app [--] [gtk-launch] [--] [firefox.desktop]"));
        QVERIFY(apps.launch(apps.find("telegram"), &error));
        QCOMPARE(started(), QString("uwsm-app [--] [gtk-launch] [--] [org.telegram.desktop.desktop]"));
        QVERIFY(apps.launch(apps.find("spaced"), &error));
        QCOMPARE(started(), QString("uwsm-app [--] [gtk-launch] [--] [with space.desktop]"));
        QVERIFY(apps.launch(apps.find("btop"), &error));
        QCOMPARE(started(), QString("omarchy-launch-tui [btop] [--preset] [1]"));
        // Words stay words: nothing in between reads them as a command line.
        QVERIFY(apps.launch(apps.find("tricky"), &error));
        QCOMPARE(started(), QString("omarchy-launch-tui [my tool] [--say] [a \"b\" $HOME;ls] [--icon] [%]"));
        QVERIFY(error.isEmpty());

        // Outside Omarchy, without its helpers.
        QFile::remove(m_bin + "/uwsm-app");
        QVERIFY(apps.launch(apps.find("firefox"), &error));
        QCOMPARE(started(), QString("gtk-launch [--] [firefox.desktop]"));
        QFile::remove(m_bin + "/gtk-launch");
        QVERIFY(!apps.launch(apps.find("firefox"), &error));
        QVERIFY2(error.contains("gtk-launch"), qPrintable(error));

        App gone = apps.find("firefox");
        QFile::remove(m_shared + "/firefox.desktop");
        QVERIFY(!apps.launch(gone, &error));
        QCOMPARE(error, QString("Firefox isn't installed any more."));
        QVERIFY(!apps.launch({}, &error));
        QVERIFY(!QFile::exists(m_log));
    }

    void knowsAddresses_data() {
        QTest::addColumn<QString>("said");
        QTest::addColumn<QString>("address");
        const auto row = [](const char *said, const char *address) { QTest::newRow(qPrintable(*said ? QString(said).replace('\n', "\\n") : "nothing")) << said << address; };
        row("https://example.com", "https://example.com");
        row("HTTP://example.com/a?b=c#d", "http://example.com/a?b=c#d");
        row("example.com", "https://example.com");
        row("www.example.museum", "https://www.example.museum");
        row("example.nl/pad", "https://example.nl/pad");
        row("sub.example.co.uk:8080/x", "https://sub.example.co.uk:8080/x");
        row("localhost:3000", "http://localhost:3000");
        row("192.168.1.1", "http://192.168.1.1");
        row("sam@example.com", "mailto:sam@example.com");
        row("mailto:sam@example.com?subject=Hi", "mailto:sam@example.com?subject=Hi");
        for (const char *not_ : {"", "example", "notes.txt", "report.pdf", "script.sh", "read.me.md", "main.py", "archive.zip", "photo.jpg", "a b.com",
                                 "javascript:alert(1)", "file:///etc/hosts", "ftp://example.com", "steam://run/1", "https://", "https:///x",
                                 "/etc/hosts", "~/example.com", "-example.com", "example..com", ".com", "https://exa mple.com", "example.com\nrm",
                                 "http:\\\\example.com", "data:text/html,x", "3.5", "1.2.3", "e.g.", "firefox.desktop"})
            row(not_, "");
    }
    void knowsAddresses() {
        QFETCH(QString, said);
        QFETCH(QString, address);
        QCOMPARE(Apps::address(said).toString(), address);
        QCOMPARE(Apps::isAddress(said), !address.isEmpty());
    }

    void opensWhatIsSafe() {
        pretend({"uwsm-app", "xdg-open"});
        const QString files = m_dir->filePath("files");
        put(files + "/note.txt", "hello");
        put(files + "/-n", "a name like an option");
        put(files + "/photo on a stick.png", "\x89PNG\r\n\x1a\n", true);
        put(files + "/run.sh", "#!/bin/sh\n");
        put(files + "/script", "#!/bin/sh\ntrue\n", true);
        put(files + "/text with a bit.txt", "echo hi\n", true);
        put(files + "/app.desktop", entry("App"));
        put(files + "/Setup.EXE", "MZ");
        put(files + "/tool.AppImage", "x");
        put(files + "/app.deb", "x");
        put(files + "/program", QByteArray("\x7f" "ELF\x02\x01\x01\0\0\0\0\0\0\0\0\0\x02\0\x3e\0", 20));
        QFile::link(files + "/run.sh", files + "/holiday.jpg");
        QFile::link(files + "/note.txt", files + "/note.sh");
        QFile::link(files + "/note.txt", files + "/shortcut");
        QFile::link(files + "/nothing", files + "/dangling.txt");
        Apps apps({m_mine});
        QString error;
        const auto opens = [&](const QString &target) {
            error.clear();
            return apps.open(target, &error) ? started() : "no: " + error.replace(m_dir->path(), "DIR");
        };
        const QString with = "uwsm-app [--] [xdg-open] ";
        QCOMPARE(opens("https://example.com/a b"), QString("no: Omargo only opens web addresses, files and folders."));
        QCOMPARE(opens("https://example.com/a?b=c&d"), with + "[https://example.com/a?b=c&d]");
        QCOMPARE(opens("example.com"), with + "[https://example.com]");
        QCOMPARE(opens("sam@example.com"), with + "[mailto:sam@example.com]");
        QCOMPARE(opens(files), with + "[DIR/files]");
        QCOMPARE(opens(files + "/note.txt"), with + "[DIR/files/note.txt]");
        QCOMPARE(opens("file://" + files + "/note.txt"), with + "[DIR/files/note.txt]");
        QCOMPARE(opens(files + "/-n"), with + "[DIR/files/-n]");
        QCOMPARE(opens(files + "/../files/shortcut"), with + "[DIR/files/note.txt]");
        QCOMPARE(opens(files + "/photo on a stick.png"), with + "[DIR/files/photo on a stick.png]");

        for (const char *name : {"run.sh", "script", "text with a bit.txt", "app.desktop", "Setup.EXE", "tool.AppImage", "app.deb", "program",
                                    "holiday.jpg", "note.sh"})
            QCOMPARE(opens(files + "/" + name), QString("no: ") + name + " can run as a program, so Omargo leaves it to you.");
        QCOMPARE(opens(files + "/dangling.txt"), QString("no: dangling.txt isn't there."));
        QCOMPARE(opens(files + "/missing"), QString("no: missing isn't there."));
        for (const char *other : {"javascript:alert(1)", "ftp://example.com", "steam://run/1", "/dev/null"})
            QCOMPARE(opens(other), QString("no: Omargo only opens web addresses, files and folders."));
        QCOMPARE(opens(" "), QString("no: There is nothing to open."));
        QVERIFY(!QFile::exists(m_log) || contents(m_log).isEmpty());

        QFile::remove(m_bin + "/xdg-open");
        QVERIFY(opens("example.com").contains("xdg-utils"));
    }

    void understands_data() {
        QTest::addColumn<QString>("request");
        QTest::addColumn<QString>("what");
        const auto row = [](const char *request, const char *what) { QTest::newRow(*request ? request : "nothing") << request << what; };
        // Apps
        row("open firefox", "open firefox.desktop");
        row("Open Firefox.", "open firefox.desktop");
        row("open firefox please", "open firefox.desktop");
        row("Open the browser", "open com.example.Chrome.desktop");
        row("please open Firefox!", "open firefox.desktop");
        row("Can you open Firefox for me, please?", "open firefox.desktop");
        row("could you start firefox?", "open firefox.desktop");
        row("hey omargo, open firefox", "open firefox.desktop");
        row("launch the calculator", "open omacalc.desktop");
        row("start de rekenmachine", "open omacalc.desktop");
        row("open chrome alsjeblieft", "open com.example.Chrome.desktop");
        row("Kun je Firefox openen?", "open firefox.desktop");
        row("wil je de browser even starten a.u.b.", "open com.example.Chrome.desktop");
        row("open even firefox", "open firefox.desktop");
        row("start firefox op", "open firefox.desktop");
        row("open visual studio code", "open code.desktop");
        row("open a terminal", "open omarchy-terminal.desktop");
        row("open example.com", "open https://example.com");
        row("open https://example.com/pad", "open https://example.com/pad");
        row("ga naar example.nl", "open https://example.nl");
        // Windows
        row("go to firefox", "focus 0x2");
        row("switch to Firefox", "focus 0x2");
        row("ga naar firefox", "focus 0x2");
        row("schakel over naar de browser", "open com.example.Chrome.desktop");
        row("switch to mygame", "focus 0x4");
        row("go to files", "open folio.desktop");
        row("close this window", "close 0x1");
        row("Sluit dit venster", "close 0x1");
        row("kun je dit venster sluiten?", "close 0x1");
        row("fullscreen", "own fullscreen");
        row("make this window full screen", "own fullscreen");
        row("zet dit venster op volledig scherm", "own fullscreen");
        // Workspaces
        row("workspace 3", "focus workspace:3");
        row("go to workspace three", "focus workspace:3");
        row("switch to workspace 10", "focus workspace:10");
        row("ga naar werkruimte drie", "focus workspace:3");
        row("werkruimte een", "focus workspace:1");
        row("Naar werkruimte één.", "focus workspace:1");
        row("open firefox in workspace 3", "focus workspace:3, open firefox.desktop");
        row("open firefox op werkblad drie", "focus workspace:3, open firefox.desktop");
        row("move this window to workspace 2", "move 0x1 to 2");
        row("Verplaats dit venster naar werkblad twee.", "move 0x1 to 2");
        row("zet het op werkruimte 5", "move 0x1 to 5");
        row("move it to workspace 10 please", "move 0x1 to 10");
        row("next workspace", "focus workspace:+1");
        row("ga naar de vorige werkruimte", "focus workspace:-1");
        // Sound, light and screen
        row("volume up", "key XF86AudioRaiseVolume");
        row("turn the volume up", "key XF86AudioRaiseVolume");
        row("turn up the volume please", "key XF86AudioRaiseVolume");
        row("zet het geluid harder", "key XF86AudioRaiseVolume");
        row("kun je het volume omlaag doen?", "key XF86AudioLowerVolume");
        row("mute", "key XF86AudioMute");
        row("geluid uit", "key XF86AudioMute");
        row("play", "key XF86AudioPlay");
        row("pause the music", "key XF86AudioPause");
        row("pauzeer de muziek", "key XF86AudioPause");
        row("next song", "key XF86AudioNext");
        row("vorige nummer", "key XF86AudioPrev");
        row("brightness up", "key XF86MonBrightnessUp");
        row("maak het scherm donkerder", "key XF86MonBrightnessDown");
        row("take a screenshot", "own screenshot");
        row("maak een screenshot", "own screenshot");
        row("maak een schermafbeelding", "own screenshot");
        row("lock the screen", "own lock");
        row("vergrendel het scherm", "own lock");
        // Omargo itself
        row("stop", "own stop");
        row("Stop!", "own stop");
        row("stop maar", "own stop");
        row("cancel that please", "own stop");
        row("hide", "own hide");
        row("verberg je", "own hide");
        row("settings", "own settings");
        row("open de instellingen", "own settings");
        row("clear", "own clear");
        row("wis", "own clear");
        row("nieuw gesprek", "own clear");
        // In the window
        row("scroll down", "scroll 5 at 500,400");
        row("scroll een beetje omhoog", "scroll -5 at 500,400");
        row("scroll naar beneden", "scroll 5 at 500,400");
        row("scroll down a lot", "scroll 15 at 500,400");
        row("scroll to the top", "key ctrl+Home");
        row("scroll helemaal naar beneden", "key ctrl+End");
        row("copy", "key ctrl+c");
        row("plak", "key ctrl+v");
        row("undo", "key ctrl+z");
        row("maak dat ongedaan", "key ctrl+z");
        row("save", "key ctrl+s");
        row("sla op", "key ctrl+s");
        // For the AI: more to it, a question, or not clear enough.
        for (const char *more : {
                 "", " ", "?", ".", "please", "omargo", "open", "start", "go to", "workspace", "workspace 11", "workspace 0", "workspace -1",
                 "workspace 3 and 4", "open firefox and search for cats", "open firefox, then go to example.com", "open firefox en zoek naar katten",
                 "open firefox in a private window", "open the first mail", "open libreoffice", "open photoshop",
                 "open the image", "open notes.txt", "open the file report.pdf", "run the tests", "run rm -rf /", "open javascript:alert(1)",
                 "go to sleep", "go to the settings of firefox", "go to the next page", "do not open firefox", "don't mute", "zet het geluid niet uit",
                 "never close this window", "close", "sluit", "close all windows", "close firefox", "next", "previous", "volgende", "back",
                 "volume", "volume 50", "set the volume to 50%", "volume up by 10", "turn it off", "shut down", "restart", "log out",
                 "volume up?", "is firefox open?", "how do I open firefox?", "what is a workspace?", "hoe maak ik een screenshot?",
                 "why did you stop", "stop the timer", "stop listening", "clear the cache", "wis de cache", "hide the panel of firefox",
                 "settings of the printer", "wifi settings", "save as pdf", "copy the text to a file", "undo the last three things",
                 "paste my address", "scroll down until you see the price", "delete", "send", "verzenden", "type hello", "play jazz",
                 "lock the door", "exit full screen", "volume up\nopen firefox", "select a photo", "mute the tab with music"})
            QTest::newRow(qPrintable("ai: " + QString(more).replace('\n', "\\n"))) << QString(more) << QString();
    }
    void understands() {
        fillDesktop();
        QFETCH(QString, request);
        QFETCH(QString, what);
        Apps apps({m_mine, m_shared});
        const QList<Window> windows{window("0x1", "org.example.Editor", "Letter", 0), window("0x3", "firefox", "Older", 3),
                                    window("0x2", "firefox", "News", 1), window("0x4", "com.example.MyGame", "My Game", 4)};
        const Instant::Command command = Instant::match(request, apps, windows);
        QCOMPARE(shown(command), what);
        QCOMPARE(command.isValid(), !what.isEmpty());
        // What Omargo does to itself shows by itself.
        QCOMPARE(command.say.isEmpty(), what.isEmpty() || QStringList({"own stop", "own hide", "own settings", "own clear"}).contains(what));

        // Nothing skips the Gate, and it only has a question about the window.
        for (const Action &action : command.actions) {
            Gate::Step step;
            step.action = action;
            step.window = windows.first();
            const Gate::Verdict verdict = Gate::judge(step, {});
            QCOMPARE(int(verdict.answer), int(action.type == Action::CloseWindow ? Gate::Ask : Gate::Go));
            if (action.type == Action::Key)
                QCOMPARE(Input::parseCombination(action.keys.join('+')), action.keys);
        }
    }

    // Said aloud, with all that people say around it, and as a small speech model hears it.
    void understandsWhatIsSaidAloud_data() {
        QTest::addColumn<QString>("request");
        QTest::addColumn<QString>("what");
        const auto row = [](const char *request, const char *what) { QTest::newRow(request) << QString::fromUtf8(request) << what; };
        row("Alright, let's open up a calculator", "open omacalc.desktop");
        row("Very good, thank you. Now open the calculator here.", "open omacalc.desktop");
        row("Let's go and open some kind of calculator", "open omacalc.desktop");
        row("Mooi, laten we de rekenmachine openen", "open omacalc.desktop");
        row("Go to Workspace3", "focus workspace:3");
        row("Workplace 2.", "focus workspace:2");
        row("Go to WorkspaceFive.", "focus workspace:5");
        row("Okay, workspace-three.", "focus workspace:3");
        row("Okay, now going to work space 4", "focus workspace:4");
        row("Go back to workspace two", "focus workspace:2");
        row("go to workspace too", "focus workspace:2");
        row("Ga maar naar werkplek 5", "focus workspace:5");
        row("Great. Can you close the game?", "close 0x4");
        row("Close the editor please", "close 0x1");
        row("Close the app", "close 0x1");
        row("Sluit het spel", "");
        row("Sluit de editor maar", "close 0x1");
        row("Close off the editor", "close 0x1");
        row("Move the game to workspace 2", "move 0x4 to 2");
        row("Zet de editor op werkruimte 3", "move 0x1 to 3");
        row("Go to workspace 3 and open the calculator there", "focus workspace:3, open omacalc.desktop");
        row("Okay, go to workspace 3, then open the calculator", "focus workspace:3, open omacalc.desktop");
        row("In workspace 2, open the calculator", "focus workspace:2, open omacalc.desktop");
        row("Open the calculator and open Telegram", "open omacalc.desktop, open org.telegram.desktop.desktop");
        // In the browser that opens pages, that is one page.
        row("Open the browser and go to example.com", "open https://example.com");
        // Two of them, and neither is in front.
        row("Close Firefox", "");
        row("Move Firefox to workspace 2", "");
        for (const char *more : {"Close this", "Close it", "Can you close that?", "Close the tab", "Close the page and the editor", "Close the letter", "Close everything in the editor",
                                 "Take all of this away and close the app", "Close the editor and stop listening", "Close the editor and then close the app", "Don't close the editor", "I'll close the editor",
                                 "Why did you close the editor?", "Close the door", "Move the picture to workspace 2", "Move the editor to the left", "Move the editor to workspace 14",
                                 "Open the calculator and go to workspace 3", "Open the calculator and close the app", "Open Firefox and go to example.com", "Open the calculator and add two and two",
                                 "Nice, copy that", "Great, undo", "And then play", "So stop", "He said go to workspace 3", "Go to workspace 3 and 4", "Go to workspace 3 and tell me what is there",
                                 "In workspace 2, what is open?", "Thank you very much", "Let's go",
                                 // What is in a window, and what is in the wall.
                                 "Close that thing in the editor", "Close this thing in the game", "Sluit dat ding in de editor", "Can you close this email?", "Close this drawing", "Close one of the editor",
                                 "Kun je het raam even dichtdoen?", "Sluit het raam even", "Can you shut the window?", "Shut the window", "Okay, great", "Go to the third row"})
            QTest::newRow(qPrintable("ai: " + QString(more))) << QString(more) << QString();
    }
    void understandsWhatIsSaidAloud() {
        fillDesktop();
        QFETCH(QString, request);
        QFETCH(QString, what);
        Apps apps({m_mine, m_shared});
        const QList<Window> windows{window("0x1", "org.example.Editor", "Letter", 0), window("0x3", "firefox", "Older", 3), window("0x2", "firefox", "News", 1),
                                    window("0x4", "com.example.Game", "Level 3", 4)};
        QCOMPARE(shown(Instant::match(request, apps, windows)), what);
    }

    // The one they work in, when there are more of them.
    void closesTheOneInFront() {
        fillDesktop();
        Apps apps({m_mine, m_shared});
        const QList<Window> windows{window("0x2", "firefox", "News", 0), window("0x3", "firefox", "Older", 1), window("0x1", "org.example.Editor", "Letter", 2)};
        QCOMPARE(shown(Instant::match("Close the browser", apps, windows)), QString("close 0x2"));
        QCOMPARE(shown(Instant::match("Close Firefox", apps, windows)), QString("close 0x2"));
        QCOMPARE(shown(Instant::match("Move the browser to workspace 4", apps, windows)), QString("move 0x2 to 4"));
        QCOMPARE(shown(Instant::match("Close the editor", apps, windows)), QString("close 0x1"));
        QVERIFY(!Instant::match("Close the editor", apps, {}).isValid() && !Instant::match("Close the app", apps, {}).isValid());
    }

    // A website that is an app of its own isn't the browser, whatever its class says.
    void aWebAppIsNotTheBrowser() {
        fillDesktop();
        Apps apps({m_mine, m_shared});
        const Window web = window("0x1", "chrome-web.whatsapp.com__-Default", "Chats", 0), browser = window("0x2", "chromium", "News", 1);
        for (const char *name : {"browser", "web browser", "Chrome"}) {
            const QString called = name;
            QCOMPARE(shown(Instant::match("Close the " + called, apps, {web, browser})), called == "Chrome" ? QString() : QString("close 0x2"));
            QCOMPARE(shown(Instant::match("Can you close the " + called + "?", apps, {web})), QString());
            QCOMPARE(shown(Instant::match("Move the " + called + " to workspace 4", apps, {web})), QString());
        }
        QCOMPARE(shown(Instant::match("Move the browser to workspace 4", apps, {web, browser})), QString("move 0x2 to 4"));
        QCOMPARE(shown(Instant::match("Close Chrome", apps, {web, window("0x3", "google-chrome", "News", 1)})), QString("close 0x3"));
        QCOMPARE(shown(Instant::match("Can you close WhatsApp?", apps, {web, browser})), QString("close 0x1"));
    }

    void knowsTheDesktopsShortcuts() {
        fillDesktop();
        Apps apps({m_mine, m_shared});
        FakeHyprland desktop;
        desktop.answer("j/binds", QByteArray(someBinds).replace("\"Browser\"", "\"Yeller\""));
        Hyprland hyprland(desktop.directory.path());
        const Binds binds(&hyprland);
        const auto pressed = [&](const QString &request) {
            const Instant::Command command = Instant::match(request, apps, {window("0x1", "editor", "Letter", 0)}, nullptr, &binds);
            return command.actions.size() == 1 && command.actions[0].type == Action::Shortcut ? command.actions[0].text : shown(command);
        };
        QCOMPARE(pressed("Omarchy menu"), QString("Omarchy menu"));
        QCOMPARE(pressed("open the omarchy menu, please"), QString("Omarchy menu"));
        QCOMPARE(pressed("focus on next window"), QString("Focus on next window"));
        QCOMPARE(pressed("open the yeller"), QString("Yeller"));
        // What the introduction shows is done without an AI, as it says there.
        const QVariantList examples = binds.introduction().value("examples").toList();
        QCOMPARE(examples.size(), 2);
        for (const QVariant &one : examples)
            QCOMPARE(pressed(one.toMap().value("does").toString()), one.toMap().value("does").toString());
        // What Omargo does itself, and an app by that name, come first.
        QCOMPARE(pressed("close window"), QString("close 0x1"));
        QCOMPARE(pressed("open firefox"), QString("open firefox.desktop"));
        QCOMPARE(pressed("make coffee"), QString());
        QCOMPARE(Instant::match("omarchy menu", apps, {}, nullptr, &binds).say, QString("Omarchy menu"));
    }

    void opensAndClosesTheScratchpad_data() {
        QTest::addColumn<QString>("request");
        QTest::addColumn<QString>("closed"); // What comes of it then, and when it is open.
        QTest::addColumn<QString>("open");
        const auto row = [](const char *request, const char *closed, const char *open) { QTest::newRow(request) << QString::fromUtf8(request) << closed << open; };
        for (const char *request : {"Okay, please open up that scratch pad.", "Open scratchpad", "Can you show me the scratchpad, please?", "bring up the chat scratchpad", "open de scratchpad even", "laat mijn scratchpad zien"})
            row(request, "press", "go to 0x5");
        for (const char *request : {"Close the scratchpad, please.", "hide the scratch pad", "Okay, you can close my scratchpad again", "sluit de scratchpad", "de scratchpad sluiten", "je mag mijn scratchpad sluiten"})
            row(request, "", "press");
        for (const char *request : {"toggle my scratchpad", "Scratchpad", "toggle chat scratchpad"})
            row(request, "press", "press");
        for (const char *request : {"open my scratch folder", "move this to the scratchpad", "close the note in my scratchpad", "open the scratchpad and write hello", "what is a scratchpad", "don't open the scratchpad"})
            row(request, "", "");
    }
    void opensAndClosesTheScratchpad() {
        QFETCH(QString, request);
        Apps apps({m_mine});
        for (const bool isOpen : {false, true}) {
            QFETCH(QString, closed);
            QFETCH(QString, open);
            FakeHyprland desktop;
            desktop.answer("j/binds", QByteArray(someBinds).replace("\"Omarchy menu\"", "\"Toggle chat scratchpad\""));
            desktop.answer("j/monitors", R"([{"id":0,"name":"A","width":1000,"height":1000,"x":0,"y":0,"scale":1,"focused":true,"activeWorkspace":{"name":"1"},"specialWorkspace":{"name":")"
                           + QByteArray(isOpen ? "special:scratchpad" : "") + R"("}}])");
            Hyprland hyprland(desktop.directory.path());
            const Binds binds(&hyprland);
            Window letter = window("0x1", "editor", "Letter", 0), chat = window("0x5", "chat", "Chat", 1), older = window("0x6", "chat", "Older", 2);
            letter.workspace = "1";
            chat.workspace = older.workspace = "special:scratchpad";
            const Instant::Command command = Instant::match(request, apps, {letter, older, chat}, nullptr, &binds);
            QString does;
            if (command.actions.size() == 1)
                does = command.actions[0].type == Action::Shortcut ? "press" : command.actions[0].type == Action::Focus ? "go to " + command.actions[0].window : "something else";
            QCOMPARE(does, isOpen ? open : closed);
        }
    }

    // Only what is plainly about the screen, and only where something records it.
    void recordsTheScreen_data() {
        QTest::addColumn<QString>("request");
        QTest::addColumn<QString>("does");
        const auto row = [](const char *request, const char *does) { QTest::newRow(request) << QString::fromUtf8(request) << does; };
        row("Record my screen", "record");
        row("can you start a screen recording, please", "record");
        row("Start recording the screen with sound", "record sound");
        row("record the screen with my microphone", "record microphone");
        row("start a screen recording with sound and microphone", "record sound microphone");
        row("start een schermopname", "record");
        row("neem mijn scherm op met geluid", "record sound");
        row("Stop the screen recording.", "record stop");
        row("stop recording my screen", "record stop");
        row("stop de schermopname", "record stop");
        row("stop met het opnemen van het scherm", "record stop");
        row("start a screen recording with the sound of this pc", "record sound");
        // An app may be recording, or something else is meant.
        row("stop recording", "");
        row("start recording", "");
        row("record the screen with Fred", "");
        row("stop", "stop");
    }
    void recordsTheScreen() {
        QFETCH(QString, request);
        QFETCH(QString, does);
        Apps apps({m_mine});
        FakeHyprland desktop;
        desktop.answer("j/binds", someBinds);
        Hyprland hyprland(desktop.directory.path());
        Binds binds(&hyprland);
        const Instant::Command without = Instant::match(request, apps, {}, nullptr, &binds);
        QVERIFY(without.own != "record");
        binds.add(Recorder("/bin/sh").offers());
        const Instant::Command command = Instant::match(request, apps, {}, nullptr, &binds);
        QCOMPARE(command.own == "record" ? command.value : command.own, does);
        QVERIFY(command.actions.isEmpty());
    }

    void askingToCloseAWindow_data() {
        QTest::addColumn<QString>("said");
        QTest::addColumn<QString>("wish");
        const auto row = [](const char *said, const char *wish) { QTest::newRow(said) << QString::fromUtf8(said) << wish; };
        row("Okay, you can close this window.", "asked: this window");
        row("Can you please close that window?", "asked: that window");
        row("Close the browser.", "asked: the browser");
        row("Okay, close this as well", "asked: this");
        row("Send it, and then close Outlook", "asked: Outlook");
        row("Je mag dit venster sluiten", "asked: dit venster");
        row("Sluit de browser maar", "asked: de browser");
        row("Doe Pinta maar dicht", "asked: Pinta");
        row("shut this window please", "asked: this window");
        row("Don't close this window", "denied: ");
        row("Close this. No, don't close it", "denied: ");
        row("Laat dit staan, niet sluiten", "denied: ");
        row("Close Firefox. No, I mean Chromium.", "denied: ");
        row("Sluit de browser, nee, de editor", "denied: ");
        row("Close this window. Oh wait, no.", "denied: ");
        row("No, close this window", "asked: this window");
        row("Fill in the form, but don't press Save and close", "denied: ");
        row("Don't save it and close the editor", "asked: the editor");
        row("Close all windows", "");
        row("Close the other one", "");
        row("Close this tab", "");
        row("Close this page", "");
        row("Sluit deze pagina", "");
        row("Close the website", "");
        row("Close the dialog", "");
        row("When you are done, close it when the mail is gone", "");
        row("How do I close this window?", "");
        row("I'll close this window", "");
        row("Write that we close at five", "");
        row("That was close", "");
        row("Get it close to the edge", "");
        row("Open the shop", "");
    }
    void askingToCloseAWindow() {
        QFETCH(QString, said);
        QFETCH(QString, wish);
        const Instant::Closing found = Instant::closing(said);
        QCOMPARE(found.asked ? "asked: " + found.called : found.denied ? "denied: " + found.called : QString(), wish);
    }

    void askingForARecording_data() {
        QTest::addColumn<QString>("said");
        QTest::addColumn<QString>("wish");
        const auto row = [](const char *said, const char *wish) { QTest::newRow(said) << QString::fromUtf8(said) << wish; };
        row("Record my screen while you make the drawing", "asked");
        row("Record a video of this, and I will talk over it with my microphone", "asked microphone");
        row("Neem het scherm op en doe mijn microfoon erbij", "asked microphone");
        row("Kun je een schermopname maken?", "asked");
        row("Don't record my screen", "denied");
        row("Stop the screen recording and open Files", "denied");
        row("Stop the screen recording. Then record the screen again", "asked");
        row("Film my screen while you do it", "asked");
        row("Record my screen while you open Microsoft Word", "asked");
        row("Record the screen with the sound of the speakers", "asked");
        row("Record the screen while I speak", "asked microphone");
        row("Play the film on the big screen", "");
        row("Zet de film op het grote scherm", "");
        row("Record my screen, but mute the mic", "asked silent");
        row("Record my screen with the microphone off", "asked silent");
        row("Neem mijn scherm op, maar zet de microfoon uit", "asked silent");
        row("Record my screen with my voice. Actually, no microphone.", "asked silent");
        row("Record my screen without my voice", "asked silent");
        row("Record my screen with my voice and without the sound of the PC", "asked microphone");
        row("Ik leg het uit met mijn microfoon, neem het scherm op", "asked microphone");
        row("Record my screen without sound", "asked");
        row("Neem mijn scherm op zonder geluid", "asked");
        row("Record my screen while you make the drawing, and stop the recording when you are done", "asked");
        row("Record my screen and open the shop. Then stop the screen recording.", "asked");
        row("Record my screen until the drawing is ready", "asked");
        row("Don't record my screen, and stop when you are done", "denied");
        row("Record my screen. No, don't record the screen", "denied");
        row("How do I record my screen?", "");
        row("Hoe kan ik een schermopname maken?", "");
        row("Record my screen so I can see where it goes wrong", "asked");
        row("Record the total in the last cell", "");
        row("Open the video on the desktop", "");
        row("Make the screen brighter", "");
    }
    void askingForARecording() {
        QFETCH(QString, said);
        QFETCH(QString, wish);
        const Instant::Recording found = Instant::recording(said);
        QCOMPARE(QStringList({found.asked ? "asked" : found.denied ? "denied" : "", found.microphone ? "microphone" : found.silent ? "silent" : ""}).join(' ').trimmed(), wish);
    }

    void usesWhatWasLearned() {
        fillDesktop();
        Apps apps({m_mine, m_shared});
        const QString id = "folio.desktop";
        Learned learned(m_dir->filePath("learned.json"));
        QVERIFY(!Instant::match("open the blue thing", apps, {}, &learned).isValid());
        QVERIFY(learned.learn("the blue thing", id));
        const Instant::Command command = Instant::match("Open the blue thing, please", apps, {}, &learned);
        QCOMPARE(shown(command), "open " + id);
        QCOMPARE(command.name, QString("the blue thing"));
        // Also when there is an app by that very name, until it is gone.
        QCOMPARE(shown(Instant::match("open the calculator", apps, {}, &learned)), QString("open omacalc.desktop"));
        learned.learn("the calculator", id);
        QCOMPARE(shown(Instant::match("open the calculator", apps, {}, &learned)), "open " + id);
        learned.learn("the calculator", "gone.desktop");
        QCOMPARE(shown(Instant::match("open the calculator", apps, {}, &learned)), QString("open omacalc.desktop"));
        learned.learn("the red thing", "gone.desktop");
        QVERIFY(!Instant::match("open the red thing", apps, {}, &learned).isValid());
        learned.learn("the tracker", "https://example.org/board");
        learned.learn("the tracker", "https://example.org/board");
        QCOMPARE(shown(Instant::match("ga naar the tracker", apps, {}, &learned)), QString("open https://example.org/board"));
        learned.learn("the stuff", m_mine);
        learned.learn("the stuff", m_mine);
        QCOMPARE(shown(Instant::match("open the stuff", apps, {}, &learned)), "open " + m_mine);
    }

    void beginsWithWhatIsClear_data() {
        QTest::addColumn<QString>("request");
        QTest::addColumn<QString>("begins");
        const QString app = "open firefox.desktop";
        QTest::newRow("and") << "open firefox and search for boats" << app;
        QTest::newRow("dutch") << "Open Firefox en zoek naar boten" << app;
        QTest::newRow("verb last") << "kun je firefox openen en dan zoeken naar boten?" << app;
        QTest::newRow("comma") << "open firefox, go to example.org" << app;
        QTest::newRow("then") << "please open firefox then make it full screen" << app;
        QTest::newRow("site") << "open example.org and read me the first title" << "open https://example.org";
        QTest::newRow("long") << "open firefox and " + QString("write a rather long story about it ").repeated(8) << app;
        QTest::newRow("a sentence of its own") << "Open Firefox. Then look for boats." << app;
        QTest::newRow("after a greeting") << "Okay, open Firefox. And do permanent listening." << app;
        QTest::newRow("only after a greeting") << "Okay, open Firefox." << QString();
        QTest::newRow("a workspace") << "Go to workspace 3 and write a letter" << "focus workspace:3";
        QTest::newRow("more than one") << "Okay, go to workspace 3, open Firefox and look for boats" << "focus workspace:3, " + app;
        QTest::newRow("until something that could be missed") << "Go to workspace 3 and close the window" << "focus workspace:3";
        QTest::newRow("not moving either") << "Move this window to workspace 3 and write a letter" << QString();
        QTest::newRow("only that") << "open firefox" << QString();
        QTest::newRow("unknown") << "open the blue thing and write hello" << QString();
        QTest::newRow("not opening") << "close window and open firefox" << QString();
        QTest::newRow("not now") << "don't open firefox and stay here" << QString();
        QTest::newRow("a question") << "how do I open firefox and search?" << QString();
    }
    void beginsWithWhatIsClear() {
        QFETCH(QString, request);
        QFETCH(QString, begins);
        put(m_shared + "/firefox.desktop", entry("Firefox"));
        put(m_shared + "/foot.desktop", entry("Foot"));
        Apps apps({m_mine, m_shared});
        QCOMPARE(shown(Instant::ahead(request, apps, {})), begins);
        // The window that is there will do, except for a terminal.
        const QList<Window> windows{window("0x1", "firefox", "Page", 1), window("0x2", "foot", "~", 0)};
        if (begins == "open firefox.desktop")
            QCOMPARE(shown(Instant::ahead(request, apps, windows)), QString("focus 0x1"));
        QCOMPARE(shown(Instant::ahead("open foot and run top", apps, windows)), QString("open foot.desktop"));
    }

    // What comes after it is known as well then, or it isn't.
    void whatIsLeftAfterTheFirstPart_data() {
        QTest::addColumn<QString>("request");
        QTest::addColumn<QString>("left");
        QTest::newRow("a sentence") << "Okay, open Firefox. And do permanent listening." << "do permanent listening.";
        QTest::newRow("and") << "open firefox and search for boats" << "search for boats";
        QTest::newRow("dutch") << "Open Firefox en blijf luisteren" << "blijf luisteren";
        QTest::newRow("where") << "Right, so in workspace 4, can you open a painting app?" << "can you open a painting app?";
        QTest::newRow("nothing") << "open firefox" << QString();
    }
    void whatIsLeftAfterTheFirstPart() {
        QFETCH(QString, request);
        QFETCH(QString, left);
        put(m_shared + "/firefox.desktop", entry("Firefox"));
        Apps apps({m_mine, m_shared});
        QString rest = "something";
        QCOMPARE(Instant::ahead(request, apps, {}, nullptr, &rest).isValid(), !left.isEmpty());
        QCOMPARE(rest, left);
    }

    // It may end anywhere, also in the middle of a word.
    void beginsWithWhatWasSaidSoFar_data() {
        QTest::addColumn<QString>("soFar");
        QTest::addColumn<QString>("begins");
        const auto row = [](const char *soFar, const char *begins) { QTest::newRow(soFar) << QString::fromUtf8(soFar) << begins; };
        row("Alright, let's go to Workspace 5.", "focus workspace:5");
        row("Go to workspace 3 and", "focus workspace:3");
        row("Go to workspace 3, and then...", "focus workspace:3");
        row("Go to workspace 3 and open Fire", "focus workspace:3");
        // More may come after the name: "Firefox settings".
        row("Go to workspace 3 and open Telegram", "focus workspace:3");
        row("Go to workspace 3 and open Telegram and", "focus workspace:3, open org.telegram.desktop.desktop");
        // The page that may come next opens in a browser by itself.
        row("Go to workspace 3 and open the browser and", "focus workspace:3");
        row("Open the browser and", "");
        row("Open the browser and go to", "");
        row("Open the browser and go to the news of", "");
        row("Open the browser, go to the news and", "open com.example.Chrome.desktop");
        row("Open the browser and open Telegram and", "open com.example.Chrome.desktop, open org.telegram.desktop.desktop");
        row("Open the browser and go to example.com and", "open https://example.com");
        // It is open, and what comes next tells whether they want one more.
        row("Open Files and", "");
        row("Open Files and open Telegram and", "open folio.desktop, open org.telegram.desktop.desktop");
        row("Go to workspace to and open the", "focus workspace:2");
        row("In workspace 4, can you open", "focus workspace:4");
        row("In workspace 4, can you open up a painting app and sketch", "focus workspace:4");
        row("Op werkruimte 2, kun je iets openen", "");
        row("In workspace 2, open Telegram", "focus workspace:2");
        row("Open Telegram", "");
        row("Open Telegram and", "open org.telegram.desktop.desktop");
        row("Open Telegram, dan", "open org.telegram.desktop.desktop");
        // The first of it and then the next, with what they want done there after that.
        row("Go to workspace 4, open Excel, and in column", "focus workspace:4, open calc.desktop");
        row("Open Excel and put these names in column A", "open calc.desktop");
        // Two words that came out as one.
        row("Go to workspace 4 and OpenXcel and then", "focus workspace:4, open calc.desktop");
        row("OpenTelegram and", "open org.telegram.desktop.desktop");
        // A comma where they took a breath.
        row("Go to workspace 4 and Open, Excel there. Okay, so in column", "focus workspace:4, open calc.desktop");
        row("OpenAir and", "");
        for (const char *more : {"Go to", "Go to workspace", "Close this window", "Close this window and", "Move this window to workspace 2", "Move this window to workspace 2 and", "Volume up",
                                 "In workspace 2, what is", "In workspace 2", "And", "", "Go to example.com", "If you go to workspace 3 and", "What is on workspace 3",
                                 "Go to the workspace to", "Switch to the workspace for...", "Go to workspace too"})
            QTest::newRow(qPrintable("not yet: " + QString(more))) << QString(more) << QString();
    }
    void beginsWithWhatWasSaidSoFar() {
        QFETCH(QString, soFar);
        QFETCH(QString, begins);
        fillDesktop();
        Apps apps({m_mine, m_shared});
        QCOMPARE(shown(Instant::meanwhile(soFar, apps, {window("0x1", "org.example.Editor", "Letter", 0), window("0x2", "folio", "Pictures", 1)})), begins);
    }

    void theFirstPart_data() {
        QTest::addColumn<QString>("said");
        QTest::addColumn<QString>("first");
        QTest::addColumn<QString>("after");
        const auto row = [](const char *said, const char *first, const char *after) { QTest::newRow(said) << QString::fromUtf8(said) << QString::fromUtf8(first) << QString::fromUtf8(after); };
        row("Get the notes up and write", "Get the notes up", "write");
        row("Okay, so get the notes up. Then write that it rains.", "get the notes up", "write that it rains.");
        row("Get the notes up and", "Get the notes up", "…");
        row("Get the notes up, and then", "Get the notes up", "…");
        row("Get the notes up, ", "Get the notes up", "…");
        row("Zet de notities klaar en dan", "Zet de notities klaar", "…");
        row("Get the notes up", "", "");
        row("Get the notes up.", "", "");
        row("", "", "");
    }
    void theFirstPart() {
        QFETCH(QString, said);
        QFETCH(QString, first);
        QFETCH(QString, after);
        QString rest;
        QCOMPARE(Instant::firstPart(said, &rest), first);
        QCOMPARE(rest, after);
    }

    void whatMayFollowWhileTheyTalk() {
        fillDesktop();
        Apps apps({m_mine, m_shared});
        const auto one = [](Action::Type type, const QString &what) {
            Action action;
            action.type = type;
            (type == Action::Open ? action.text : action.window) = what;
            return Instant::Command{{action}, "This", {}};
        };
        const Instant::Command place = one(Action::Focus, "workspace:3"), telegram = one(Action::Open, "org.telegram.desktop.desktop"), files = one(Action::Open, "folio.desktop");
        const QList<Window> windows{window("0x2", "folio", "Pictures", 1)};
        QCOMPARE(shown(Instant::followedBy({}, telegram, apps, windows)), QString("open org.telegram.desktop.desktop"));
        QCOMPARE(shown(Instant::followedBy(place, telegram, apps, windows)), QString("focus workspace:3, open org.telegram.desktop.desktop"));
        QCOMPARE(Instant::followedBy(place, telegram, apps, windows).say, QString("This, this"));
        // It is open, where an app comes up isn't known, and the rest can be missed.
        QVERIFY(!Instant::followedBy({}, files, apps, windows).isValid());
        QVERIFY(!Instant::followedBy(telegram, place, apps, windows).isValid());
        QVERIFY(!Instant::followedBy({}, one(Action::CloseWindow, "0x2"), apps, windows).isValid());
        QVERIFY(!Instant::followedBy(place, {}, apps, windows).isValid());
    }

    void listeningAllTheTimeIsASetting_data() {
        QTest::addColumn<QString>("request");
        QTest::addColumn<QString>("value"); // Nothing when it is something else.
        const auto row = [](const char *request, const char *value) { QTest::newRow(request) << QString::fromUtf8(request) << value; };
        row("do permanent listening", "always");
        row("Turn on permanent listening", "always");
        row("keep listening to me", "always");
        row("always listen", "always");
        row("Blijf luisteren", "always");
        row("Zet altijd luisteren aan", "always");
        row("turn off permanent listening", "held");
        row("only listen while I hold the key", "held");
        row("listen to this song", "");
        row("keep listening to the radio", "");
    }
    void listeningAllTheTimeIsASetting() {
        QFETCH(QString, request);
        QFETCH(QString, value);
        Apps apps({m_mine});
        const Instant::Command command = Instant::match(request, apps, {});
        QCOMPARE(command.setting == "listening" ? command.value : QString(), value);
    }

    void looksAtTheWindow() {
        fillDesktop();
        Apps apps({m_mine, m_shared});
        // Nothing has the keyboard: there is no "this window".
        for (const char *said : {"close this window", "copy", "scroll down", "fullscreen", "save"})
            QVERIFY2(!Instant::match(said, apps, {}).isValid(), said);
        QCOMPARE(shown(Instant::match("volume up", apps, {})), QString("key XF86AudioRaiseVolume"));

        Window terminal = window("0x5", "foot", "~", 0);
        QCOMPARE(shown(Instant::match("copy", apps, {terminal})), QString("key ctrl+shift+c"));
        QCOMPARE(shown(Instant::match("paste", apps, {terminal})), QString("key ctrl+shift+v"));
        for (const char *said : {"save", "undo", "select all", "cut", "scroll to top"})
            QVERIFY2(!Instant::match(said, apps, {terminal}).isValid(), said);

        Window film = window("0x6", "mpv", "Film", 0);
        film.fullscreen = true;
        QCOMPARE(shown(Instant::match("exit full screen", apps, {film})), QString("own fullscreen"));

        // Two different apps under one name.
        const QList<Window> twins{window("0x7", "org.a.Player", "A", 0), window("0x8", "org.b.Player", "B", 1)};
        QVERIFY(!Instant::match("switch to player", apps, twins).isValid());
    }

    void saysWhatItDoes() {
        fillDesktop();
        Apps apps({m_mine, m_shared});
        QCOMPARE(Instant::match("open firefox", apps, {}).say, QString("Opening Firefox"));
        QCOMPARE(Instant::match("open example.com/pad", apps, {}).say, QString("Opening example.com"));
        QCOMPARE(Instant::match("workspace 3", apps, {}).say, QString("Workspace 3"));
        QCOMPARE(Instant::match("go to firefox", apps, {window("0x2", "firefox", "News", 1)}).say, QString("Going to Firefox"));
    }

    void knowsAWordForItself_data() {
        using Word = Instant::Word;
        QTest::addColumn<QString>("said");
        QTest::addColumn<Instant::Word>("word");
        const auto add = [](const char *said, Word word) { QTest::newRow(said) << QString::fromUtf8(said) << word; };
        add("Stop.", Word::Stop);
        add("Stop maar.", Word::Stop);
        add("Okay, stop now please!", Word::Stop);
        add("never mind", Word::Stop);
        add("Stop listening.", Word::Deaf);
        add("Omargo, stop met luisteren.", Word::Deaf);
        add("Zet de microfoon uit", Word::Deaf);
        add("Okay, you can stop listening.", Word::Deaf);
        add("You can stop listening now, thanks", Word::Deaf);
        add("Could you please stop listening?", Word::Deaf);
        add("Je mag nu stoppen met luisteren.", Word::Deaf);
        add("Oké, je kunt wel stoppen met luisteren", Word::Deaf);
        add("You can stop now.", Word::Stop);
        add("You may continue", Word::GoOn);
        // What somebody can do is no yes to a question.
        add("You can do it", Word::None);
        add("Can you do it?", Word::None);
        add("Wacht even.", Word::Wait);
        add("Hold on", Word::Wait);
        add("Ga verder.", Word::GoOn);
        add("Continue.", Word::GoOn);
        add("Ja, doe maar.", Word::Yes);
        add("Yes please", Word::Yes);
        add("No, don’t.", Word::No);
        add("Nee, dank je.", Word::No);
        add("Doe maar niet.", Word::No);
        // Said more than once, or with something small around it.
        add("Nee, nee, nee!", Word::No);
        add("Nee hoor.", Word::No);
        add("Stop, stop, stop!", Word::Stop);
        add("Stop nou.", Word::Stop);
        add("Nee, stop!", Word::Stop);
        add("No, no, wait.", Word::Wait);
        add("Dat is goed.", Word::Yes);
        add("Akkoord", Word::Yes);
        add("Wees stil.", Word::Quiet);
        add("Wees even still.", Word::Quiet);
        add("Hou even je mond", Word::Quiet);
        add("Hou op met praten.", Word::Quiet);
        add("That's enough, thanks", Word::None);
        add("That’s enough.", Word::Quiet);
        add("Genoeg", Word::Quiet);
        add("Oké.", Word::Filler);
        add("Thank you!", Word::Filler);
        // More than the word, so it is about something.
        add("Stop the music", Word::None);
        add("Stop de muziek even", Word::None);
        add("Yes, but not that one", Word::None);
        add("Ja maar", Word::None);
        add("Ja maar dan", Word::None);
        add("Nou ja", Word::None);
        add("Omargo, nou ja", Word::None);
        add("Nee, die niet", Word::None);
        add("Nee, ga door", Word::None);
        add("Stil water", Word::None);
        add("Don't open it", Word::None);
        add("Wait for the download to finish", Word::None);
        add("Continue with the second page", Word::None);
        add("Open the browser", Word::None);
        add("Is dat goed zo?", Word::None);
        add("", Word::None);
        add("...", Word::None);
    }
    void knowsAWordForItself() {
        QFETCH(QString, said);
        QFETCH(Instant::Word, word);
        QCOMPARE(Instant::word(said), word);
    }

    // It approves sending and deleting, so nothing else may be in the sentence.
    void knowsANaturalYes_data() {
        QTest::addColumn<QString>("said");
        QTest::addColumn<QString>("question");
        QTest::addColumn<bool>("yes");
        const auto add = [](const char *said, bool yes, const char *question = "Send this?") {
            QTest::newRow(qPrintable(QString::fromUtf8(said) + " / " + question)) << QString::fromUtf8(said) << QString(question) << yes;
        };
        for (const char *said : {"Ja.", "Yes!", "Ja, verstuur maar.", "Ja, prima.", "Dat is goed.", "Akkoord.", "Ja, ga door.", "Yeah, go ahead.", "Yes, send it.", "Ja, doe dat maar.",
                                 "Ja ja, doe maar!", "Oké, ja, stuur het maar.", "Omargo, ja graag.", "Yes, go ahead and send it, please.", "Ja, dat is prima hoor.", "Sure, that’s fine.", "Do it.",
                                 "Ga door.", "Ja, doe maar, graag.", "Ja, verstuur 'm maar.", "Ja, versturen.", "Ja, dank je wel."})
            add(said, true);
        for (const char *said : {"Ja, maar", "Ja maar niet naar Jan", "Ja, verstuur maar niet.", "Yes, send it tomorrow", "Yes I told her", "Ja, verstuur het, maar...", "Ja, verstuur maar?", "Ja?",
                                 "Yes, but do it", "Ja nee", "Nee, doe maar", "Ja, wacht", "Verstuur maar niet", "Oké", "Prima", "Ja, open het", "Yes, delete it", "Ja, verstuur het naar iedereen", "", "...",
                                 "Ga door?", "Nou ja", "Omargo, nou ja", "Oh ja", "Oh ja, verstuur", "Well, yes", "Hé, ja", "That’s okay", "Ja maar nu", "Ja maar dan", "Ja, verstuur maar,", "Ja, dank je, nee"})
            add(said, false);
        add("Yes, delete it.", true, "Delete this?");
        add("Ja, gooi maar weg.", true, "Move this to the trash?");
        add("Yes, uninstall it.", true, "Uninstall this?");
        // What is asked is the opposite.
        add("Yes, install it.", false, "Uninstall this?");
        add("Ja, stop maar.", false, "Stop what runs in the terminal?");
        add("Ja, voer maar uit.", true, "Run this command?");
        add("Yes, sign in.", true, "Sign in?");
        add("Yes, log me in please.", true, "Sign in?");
        add("Ja, log maar in.", true, "Sign in?");
        add("Ja, inloggen.", true, "Sign in?");
        add("Yes, sign out.", false, "Sign in?");
        add("Yes, sign out.", true, "Sign out?");
        add("Ja, log maar uit.", true, "Sign out?");
        add("Yes, sign in with the other account", false, "Sign in?");
        add("Ja, accepteer ze maar.", true, "Always accept cookies?");
        for (const char *said : {"Ja, natuurlijk.", "Yes, of course.", "Ja, dat mag.", "Yes, go for it.", "Yes, I'm sure.", "Yes, send the email.", "Ja, verstuur de mail.", "Uh, ja.", "Um, yes.",
                                 "Natuurlijk.", "Of course.", "Absolutely.", "Doe het maar.", "Just do it.", "Je mag het versturen.", "Okay, send it.", "Verstuur de mail maar.", "Ja klopt", "Ja, verstuur het bericht maar.", "Stuur maar.", "Prima, verstuur maar.", "Dat mag wel.",
                                 "Zeker weten.", "Ja, ik weet het zeker.", "Bevestig.", "Jep."})
            add(said, true);
        add("I agree", true, "Agree to this?");
        add("Yes, I agree", true, "Agree to this?");
        add("Ik ga akkoord", true, "Agree to this?");
        add("Yes, close all", true, "Close all windows?");
        add("Ja, sla maar op", true, "Save this file?");
        add("Close the window", true, "Close this window?");
        add("Yes, delete the file", true, "Delete this?");
        add("Yes, restart", true, "Restart or turn off?");
        add("Gooi maar weg", true, "Delete this?");
        add("Gooi het maar weg", true, "Delete this?");
        add("Throw it away", true, "Delete this?");
        add("Voer maar uit", true, "Run this command?");
        add("Ja, pas het maar aan", true, "Change this setting?");
    }
    void knowsANaturalYes() {
        QFETCH(QString, said);
        QFETCH(QString, question);
        QFETCH(bool, yes);
        QCOMPARE(Instant::agrees(said, question), yes);
    }

    // What to do is said instead of yes, in the words on the button or in their own.
    void sayingTheButtonIsAYes_data() {
        QTest::addColumn<QString>("said");
        QTest::addColumn<bool>("yes");
        for (const char *said : {"Nu inloggen", "inloggen", "Ja, inloggen", "klik op nu inloggen", "Klik maar op de knop nu inloggen", "Druk op inloggen, alsjeblieft", "Omargo, nu inloggen!", "yes, press nu inloggen", "je mag nu inloggen"})
            QTest::newRow(said) << QString::fromUtf8(said) << true;
        for (const char *said : {"niet inloggen", "nee, niet nu inloggen", "don't press inloggen", "inloggen?", "moet ik nu inloggen of straks", "inloggen met een ander account", "eerst inloggen bij de bank", "klik op", "nu", "druk op uitloggen", "ja maar", "op de knop"})
            QTest::newRow(said) << QString::fromUtf8(said) << false;
    }
    void sayingTheButtonIsAYes() {
        QFETCH(QString, said);
        QFETCH(bool, yes);
        QCOMPARE(Instant::agrees(said, "Sign in?", {"NU INLOGGEN", QString()}), yes);
    }
    void sayingWhatToDoIsAYes() {
        for (const char *said : {"send it", "Send it now", "verstuur maar", "Verstuur het maar", "just send it", "stuur hem maar? ", "press send", "Okay, send it", "Oké, verstuur maar"})
            QCOMPARE(Instant::agrees(said, "Send this message?"), !QByteArray(said).contains('?'));
        for (const char *said : {"send it tomorrow", "send the other one", "don't send it", "verstuur het niet", "delete it", "send me that", "stuur het naar Anna"})
            QVERIFY2(!Instant::agrees(said, "Send this message?"), said);
        // The button is about something else.
        QVERIFY(!Instant::agrees("Delete", "Send this message?", {"Send"}));
        QVERIFY(Instant::agrees("versturen", "Go ahead with this?", {"Versturen"}));
        QVERIFY(Instant::agrees("Klik op OK", "Go ahead with this?", {"OK"}) && !Instant::agrees("Okay.", "Go ahead with this?", {"Okay"}));
    }

    // With the microphone open these can be about anything.
    void otherWordsAreNoYes_data() {
        QTest::addColumn<QString>("question");
        QTest::addColumn<QString>("button");
        const auto rows = [](const char *question, const char *button, const QStringList &all) {
            for (const QString &said : all)
                QTest::newRow(qPrintable(said + " / " + question + ' ' + button)) << question << button;
        };
        rows("Send this?", "Send", {"And then send it.", "En dan versturen", "Maar dan versturen", "Stuur het aan", "Stuur die aan…", "Send it in…", "Stuur het naar", "Eerst versturen", "the send", "stuur", "Press cancel"});
        rows("Delete this?", "Delete", {"Clear.", "Okay, clear.", "Clear, thanks.", "The trash.", "Then delete it", "press cancel", "Archive it", "the delete", "Dat wissen"});
        rows("Publish this?", "Publish", {"De post.", "Die Post.", "The post…", "Dat deel…", "Het deel…", "Die plaats", "post", "deel"});
        rows("Change this setting?", "", {"Dan pas.", "Nu pas.", "The change…", "That change…", "Change that"});
        rows("Download or start this program?", "", {"The download…", "start", "Download"});
        rows("Run this command?", "", {"And then run it", "the run"});
        rows("Install this?", "", {"En dan installeren"});
        rows("Drop this in the terminal?", "", {"Drop it.", "Just drop it.", "drop"});
        rows("Click this?", "Check in", {"Check that.", "Check it", "Check dat even.", "check"});
        rows("Click this?", "Vraag aan", {"De vraag…", "Vraag dat", "vraag"});
        rows("Click this?", "Not now", {"Not that.", "Not this, please", "not"});
        rows("Click this?", "Click here", {"Here.", "Hier, alsjeblieft."});
        rows("Click this?", "Got it", {"Got that.", "got"});
        rows("Click this?", "No", {"No", "nee"});
        rows("Click this?", "Cancel", {"cancel", "stop"});
        rows("Sign in?", "Log in", {"Log that", "Log dat even", "log"});
        // Said to a child, to somebody at the door, or about the traffic.
        rows("Delete this?", "Delete", {"Delete the folder", "Verwijder het bestand", "Gooi hem!", "Throw it!", "gooi", "Ja maar verwijderen", "Ja, gooi hem"});
        rows("Run this command?", "Run it", {"Draai het.", "Draai hem even.", "Ja maar uitvoeren", "voer"});
        rows("Send this?", "Send", {"Stuur ze weg.", "Ja, stuur ze weg", "Ja maar versturen", "Okay maar versturen", "Ja, stuur die aan", "Send the other mail", "Send the file", "Verstuur de link", "Dat mag niet", "Zeker niet", "Ja nu niet", "Fine, whatever", "Stuur het maar door", "Prima, tot morgen"});
        rows("Close this window?", "Close it", {"Ja maar sluiten", "Ja, sluit maar aan", "Ja, sluit dat uit"});
        rows("Change this setting?", "Change it", {"Ja, pas op!", "Ja, pas maar op", "Pas op", "Ja, pas."});
        rows("Press Enter in the terminal?", "Press Enter", {"Ja, druk dat af", "druk", "enter"});
    }
    void otherWordsAreNoYes() {
        QFETCH(QString, question);
        QFETCH(QString, button);
        const QString said = QString::fromUtf8(QTest::currentDataTag()).section(" / ", 0, 0);
        QVERIFY(!Instant::agrees(said, question, {button}));
    }
    void knowsWhatToDoWithUnsavedWork_data() {
        QTest::addColumn<QString>("said");
        QTest::addColumn<int>("wish");
        const auto rows = [](Instant::Saving wish, const QStringList &all) {
            for (const QString &said : all)
                QTest::newRow(qPrintable(said)) << said << int(wish);
        };
        rows(Instant::Saving::Leave, {"Niet opslaan.", "Nee, niet opslaan", "Ja, niet opslaan", "niet op slaan", "Niet bewaren hoor", "Sla maar niet op", "Je hoeft het niet op te slaan", "Hoeft niet opgeslagen te worden",
                                      "Opslaan is niet nodig", "Gooi maar weg", "Ja, gooi het maar weg", "Weggooien", "Mag weg", "Dat mag weg hoor", "Weg ermee", "Sluit maar zonder opslaan", "Zonder op te slaan",
                                      "Sluit het zonder op te slaan af", "Don't save", "Don’t Save", "Don't save it.", "No, don't save it", "Yes, don't save", "Do not save the changes", "No need to save it", "You don't have to save this",
                                      "Discard", "Discard the changes", "Throw it away", "just throw it away please", "Close without saving", "Without saving", "Omargo, don't save", "No. Don't save.", "Nee. Niet opslaan.",
                                      "Discard draft", "Yes, discard the draft", "Discard all changes", "Don't save changes", "Niks opslaan", "Sla niks op", "Opslaan hoeft niet",
                                      "Dat hoef je niet op te slaan", "Nee, dat hoef je niet op te slaan", "Dit hoef je niet te bewaren"});
        rows(Instant::Saving::Save, {"Save", "Save it", "Yes, save it", "No, save it first", "Save the document", "Save it as Letter", "Opslaan", "Ja, opslaan", "Nee, wel opslaan", "Sla het op", "Sla maar op", "Nee, sla het eerst op",
                                     "Bewaar het maar", "Sla het op als brief", "Don't throw it away", "Niet weggooien", "Gooi het niet weg", "Don't discard the changes",
                                     // Without their signs these would say the opposite.
                                     "Don't! Save it!", "Don’t, save it", "Never, keep it", "No, saving it.", "Nee, niet! Opslaan!", "Nee, niks. Opslaan.", "Niet... bewaren!",
                                     "Gooi niks weg", "Nee, niks weggooien!", "Niets weggooien", "Mag niks weg", "Je mag niks weggooien", "Throw nothing away",
                                     "Save changes", "Save As…", "Save all", "Opslaan als", "Save draft", "Save it, don't throw it away", "Opslaan, niet weggooien"});
        rows(Instant::Saving::Unsaid, {"", "Yes", "Nee", "Don't", "Niet doen", "Did you save it?", "Niet opslaan?", "Is it saved", "Save me a seat", "Heb je het opgeslagen", "Close it", "Sluit maar", "The other one",
                                       "Don't save the date for them", "Gooi de bal weg", "Hij slaat het op", "I don't save much these days", "You save", "Cancel",
                                       // Those are about something in the room, or a question.
                                       "That can go", "Die kan weg", "Ze mag weg", "Die mag weg", "Mag dat weg", "Kan het weg", "Hoef je dat niet op te slaan", "Hoef je niet op te slaan", "Dat hoef je niet op te slaan?", "Don't lose it, throw it", "Don't save. Close it"});
    }
    void knowsWhatToDoWithUnsavedWork() {
        QFETCH(QString, said);
        QFETCH(int, wish);
        QCOMPARE(int(Instant::saving(said)), wish);
    }
    // In the middle of more, and the last counts.
    void knowsWhatToDoWithUnsavedWorkInPassing() {
        const auto wish = [](const char *said) { return Instant::savingIn(QString::fromUtf8(said)); };
        for (const char *said : {"Close the drawing and don't save it", "Close the window without saving", "sluit de tekening zonder op te slaan", "Close it. Don't save the changes.", "Close the editor, don't save.",
                                 "Sluit het venster en niet opslaan", "Save it. No, don't save it", "Don't save"})
            QVERIFY2(wish(said) == Instant::Saving::Leave, said);
        for (const char *said : {"Save it and close the drawing", "Don't save it. No, save it", "sla het op en sluit het venster"})
            QVERIFY2(wish(said) == Instant::Saving::Save, said);
        for (const char *said : {"Close the drawing", "open the editor and write a letter", "", "save me a seat and close the door"})
            QVERIFY2(wish(said) == Instant::Saving::Unsaid, said);
    }
    void knowsWhatElseIsSaidOfIt() {
        for (const char *said : {"Don't save", "Niet opslaan", "Sla het niet op", "zonder op te slaan", "Je hoeft het niet te bewaren"})
            QVERIFY2(Instant::speaksOfSaving(said), said);
        for (const char *said : {"Gooi maar weg", "Throw it away", "Discard", "Slaap er een nacht over"})
            QVERIFY2(!Instant::speaksOfSaving(said), said);
        for (const char *said : {"Cancel", "Cancel.", "No, cancel", "Annuleren", "Annuleer maar", "cancel it please"})
            QVERIFY2(Instant::isCancel(said), said);
        for (const char *said : {"", "Stop", "Never mind", "No", "Cancel the meeting", "Don't cancel"})
            QVERIFY2(!Instant::isCancel(said), said);
        for (const char *said : {"I'm sure", "I am sure.", "Yes, I am sure", "I'm quite sure", "Ik weet het zeker", "Ja, ik weet het heel zeker.", "Heel zeker"})
            QVERIFY2(Instant::isSure(said), said);
        for (const char *said : {"", "I'm not sure", "Are you sure", "I'm sure it was here", "Really", "Ik weet het niet zeker", "Zeker niet"})
            QVERIFY2(!Instant::isSure(said), said);
    }

    void knowsWhereToSignIn() {
        const auto place = [](const char *said) { return Instant::signInPlace(QString::fromUtf8(said)); };
        QCOMPARE(place("Log in to Folio"), QString("Folio"));
        QCOMPARE(place("Log in to my mail and see whether Sam wrote"), QString("my mail"));
        QCOMPARE(place("log in bij Folio"), QString("Folio"));
        QCOMPARE(place("Log in op deze site, alles is al ingevuld"), QString("deze site"));
        QCOMPARE(place("kun je bij de webshop inloggen?"), QString("de webshop"));
        QCOMPARE(place("log bij de webshop in"), QString("de webshop"));
        for (const char *said : {"Log in", "inloggen", "Sign in, please", "Log me in and read the first mail"})
            QCOMPARE(place(said), QString());
    }

    void theWholeNameIsAYes() {
        const auto yes = [](const char *said, const char *button, const char *question = "Click this?") { return Instant::agrees(said, question, {button}); };
        QVERIFY(yes("Check in", "Check in") && yes("Click check in, please", "Check in") && yes("Vraag maar aan", "Vraag maar aan") && yes("Klik op vraag aan", "Vraag aan"));
        QVERIFY(yes("Not now", "Not now") && yes("Click here", "Click here") && yes("Got it", "Got it") && yes("press the button got it", "Got it"));
        QVERIFY(yes("Don't save", "Don’t Save", "Go on without saving?") && !yes("Save", "Don’t Save", "Go on without saving?") && !yes("Save it", "Don’t Save", "Go on without saving?") && yes("Move it there", "Move it there", "Move this to the trash?"));
        QVERIFY(yes("Press Enter", "Press Enter", "Press Enter in the terminal?") && yes("Yes, press Enter.", "Press Enter", "Press Enter in the terminal?") && yes("Okay, press Enter, please", "Press Enter", "Press Enter in the terminal?")
                && yes("Ja, druk maar op enter", "Press Enter", "Press Enter in the terminal?") && yes("Okay, click here please", "Click here") && yes("yes, drop it", "Drop it there", "Drop this in the terminal?"));
        for (const char *said : {"Post it", "Share it", "Deel het maar", "Plaats het", "publish it now"})
            QVERIFY2(yes(said, "", "Publish or share or post this?"), said);
        QVERIFY(yes("Clear it", "", "Clear this?") && yes("Run it", "", "Run this command?") && yes("stuur maar", "", "Send this?") && !yes("stuur", "", "Send this?") && yes("Stuur het maar", "", "Send this?"));
    }

    void whatAButtonIsCalledIsAllOfIt() {
        for (const char *said : {"Don't save", "don’t save", "Press don't save.", "just don't save please", "the Don't Save button", "ok, don't save"})
            QVERIFY2(Instant::saysButton(said, "Don’t Save"), said);
        for (const char *said : {"save", "don't save it as a picture", "don't save?", "and then don't save", "but don't save", ""})
            QVERIFY2(!Instant::saysButton(said, "Don’t Save"), said);
        QVERIFY(Instant::saysButton("log in", "Now log in") && !Instant::saysButton("not", "Not now") && !Instant::saysButton("anything", "…"));
        QString how;
        QCOMPARE(Instant::withoutLeaving("Close the app, and don't save it.", &how) + '/' + how, QString("Close the app/and don't save it"));
        QCOMPARE(Instant::withoutLeaving("don't save, just close Firefox", &how) + '/' + how, QString("just close Firefox/don't save"));
        QCOMPARE(Instant::withoutLeaving("sluit de app zonder op te slaan", &how) + '/' + how, QString("sluit de app/zonder op te slaan"));
        for (const char *said : {"close the app", "don't save", "close it and save it", "close it, don't save, and open Firefox", "can you close it without saving?", "discard it and don't save"})
            QVERIFY2(Instant::withoutLeaving(said, &how).isEmpty(), said);
        QCOMPARE(Instant::savingIn("gooi maar weg"), Instant::Saving::Leave);
        QVERIFY(Instant::closing("close the app without saving").asked && !Instant::closing("don't close the app").asked);
        QVERIFY(Instant::saysWhereToSave("save it as a picture") && Instant::saysWhereToSave("bewaar het in documenten"));
        QVERIFY(!Instant::saysWhereToSave("save it") && !Instant::saysWhereToSave("don't save it") && !Instant::saysWhereToSave("put it in the sheet"));
    }

    void knowsWhoWantsToBeSignedIn_data() {
        QTest::addColumn<QString>("said");
        QTest::addColumn<int>("wish");
        const auto rows = [](Instant::SignIn wish, const QStringList &all) {
            for (const QString &said : all)
                QTest::newRow(qPrintable(said)) << said << int(wish);
        };
        rows(Instant::SignIn::Asked, {"Log in", "Sign in.", "Please sign me in", "log in to example.com", "Can you log in for me?", "could you sign in to my account at Folio", "Omargo, log in",
                                      "Go to example.com and sign in", "log into the webshop and open my orders", "Open the shop, then sign in and look for my last order", "I want to sign in",
                                      "I'd like to log in to my mail", "I need to log in here", "Press the log in button", "click Sign in", "Just login please", "don't forget to log in",
                                      "The password is filled in already, just sign in", "No, sign in with the other one", "Sign out and sign in again", "log in, don't open anything else",
                                      "Log in", "log even in", "Log maar in.", "kun je inloggen?", "Kan je me even inloggen op example.nl", "wil je bij de webshop inloggen", "log voor me in",
                                      "log bij de webwinkel in", "Log in op de site", "Ik wil inloggen", "ga naar example.nl en log in", "Nee, log dan in", "klik op inloggen", "druk op de inlogknop",
                                      "meld me aan", "Meld je aan bij Folio", "niet vergeten in te loggen", "log hier in", "Melde dich an", "logge mich ein", "kannst du mich einloggen", "Connecte-toi", "inicia sesión"});
        rows(Instant::SignIn::Denied, {"Don't sign in", "do not log in", "Open the shop but don't log in", "never sign in there", "Look around without signing in, so don't sign in", "you don't have to log in",
                                       "No need to log in", "let me sign in first", "I'll log in myself", "I will sign in", "Log in. No, don't log in", "Don't go there and sign in",
                                       "log niet in", "niet inloggen", "je hoeft niet in te loggen", "zonder in te loggen", "ik log zelf in", "laat mij inloggen", "ik ga even inloggen", "Meld je niet aan", "Nicht anmelden"});
        rows(Instant::SignIn::Unsaid, {"", "Open the mail", "sign out", "log out", "log uit", "How do I log in?", "Where can I sign in", "did you sign in?", "What happens when I log in", "Should I log in here?",
                                       "open the login page", "go to the sign in screen", "Is this the login form?", "What's my login", "my login is saved", "The login failed", "Read the login details", "search for log in with google",
                                       "remind me to sign in", "Write a mail about how to log in", "Tell me before you sign in", "it asks me to log in", "The site wants me to sign in every time", "Open the page where I sign in",
                                       "log the hours in the sheet", "log my miles in the spreadsheet", "sign the form in the mail", "sign in later", "go to login.example.com",
                                       "Hoe log ik in?", "waar moet ik inloggen", "moet ik hier inloggen?", "heb je ingelogd?", "open de inlogpagina", "wat gebeurt er als ik inlog", "zoek op inloggen", "log uit bij de webshop",
                                       "Wo kann ich mich anmelden", "Delete the message", "sign up for the newsletter", "create an account"});
    }
    void knowsWhoWantsToBeSignedIn() {
        QFETCH(QString, said);
        QFETCH(int, wish);
        QCOMPARE(int(Instant::signIn(said)), wish);
    }

    void knowsACorrection() {
        for (const char *said : {"Nee, niet die, de andere", "Omargo, nee, de andere", "Not that one", "Oh nee, de linker", "No, the second", "Wacht, eerst dit", "Stop de muziek", "Don’t send it"})
            QVERIFY2(Instant::beginsWithNo(QString::fromUtf8(said)), said);
        for (const char *said : {"And the second one as well", "Ja, die ook", "Omargo, en de volgende", "Nothing else", "Not bad", "Noteer dit", "Stopcontact"})
            QVERIFY2(!Instant::beginsWithNo(QString::fromUtf8(said)), said);
    }

    void changesItsOwnSettings_data() {
        QTest::addColumn<QString>("said");
        QTest::addColumn<QString>("what");
        const auto all = [](const char *what, const QStringList &said) {
            for (const QString &one : said)
                QTest::newRow(qPrintable(one)) << one << what;
        };
        all("set answer_aloud on", {"voice mode on", "Turn on voice mode.", "turn voice mode on", "turn your voice on", "enable voice mode", "talk back again", "Talk back to me", "Start talking back, please",
                                    "Can you talk back again?", "answer out loud", "voice mode aan", "Zet voice mode weer aan", "praat weer terug", "Praat maar weer", "je mag weer terugpraten", "stem aan", "Antwoord hardop"});
        all("set answer_aloud off", {"voice mode off", "Turn voice mode off", "switch off voice mode", "stop talking back", "Stop talking back to me.", "Don't talk back anymore", "Don’t talk back any more",
                                     "zet voice mode uit", "zet je stem uit", "Voice mode uit.", "praat niet meer terug", "praat niet meer", "niet meer terugpraten", "stem uit", "schakel voice mode uit", "Stop met terugpraten"});
        all("set fast_mode on", {"fast mode on", "turn on fast mode", "use fast mode", "Zet fast mode aan", "zet de snelle modus aan", "Switch to fast mode"});
        all("set fast_mode off", {"fast mode off", "turn fast mode off", "stop using fast mode", "fast mode uit", "zet de snelle modus uit"});
        all("set debug_log on", {"debug log on", "turn on the debug log", "turn on your debug log", "zet het debug log aan", "zet je debuglog aan"});
        all("set debug_log off", {"debug log off", "turn the debug log off", "debuglog uit"});
        all("set mark", {"log that", "Can you log that?", "Okay, log that please", "log this", "log dat even", "Omargo, log dat", "note that down in the log", "put that in the debug log", "make a note of that in the log",
                         "zet dat in het log", "Zet dat even in je logboek", "schrijf dat op in het log", "Okay, that's not right. Can you log that?", "That's wrong, log that.", "Dat klopt niet, zet dat in het log"});
        all("set model gpt-6.2-sol", {"switch to Sol", "Use Sol", "use the Sol model", "schakel over naar Sol", "Schakel weer over naar Sol", "wissel naar 6.2 Sol", "gebruik het Sol-model", "gebruik Sol",
                                      "Switch back to Sol", "switch to GPT 6.2 Sol, please", "change the model to Sol", "zet het model op Sol", "Omargo, stap over op Sol", "Use Sol from now on"});
        all("set model gpt-6.1-sol", {"switch to 6.1 Sol", "use GPT-6.1 Sol", "wissel naar Sol 6.1"});
        all("set model gpt-6-terra", {"use Terra", "gebruik Terra", "switch to the Terra model"});
        // Something on this PC is called that, unless it is about the model.
        all("set model gpt-6.2-astra", {"use the Astra model", "switch to the Astra model", "gebruik model Astra"});
        all("focus 0x2", {"switch to Astra", "ga naar Astra"});
        all("", {"switch to Luna"});
        all("open sol.desktop", {"open Sol"});
        all("own settings", {"settings"});
        // About something else, not sure enough, or more to it than that.
        all("", {"use Terra in the title", "voice mode is a nice feature", "log in", "log out", "log in to that", "change the model of the car in cell B2", "switch to GPT", "use 6.2", "switch to Mars", "use Astra",
                 "is voice mode on?", "is debugging going on, in Omargo?", "turn debugging on", "what is fast mode", "open Terra", "praat", "talk", "talk back to the customer", "turn on voice mode and open the mail", "log that call in the sheet",
                 "write that down", "open the log", "neem maar een sneller model", "Which model are you?", "stop", "praat met Anna", "zet dat in het document"});
    }
    // Words: whether it is a mark. Rest: what else is to be done with it.
    void hearsThatSomethingHasToBeLogged_data() {
        QTest::addColumn<QString>("said");
        QTest::addColumn<bool>("busy");
        QTest::addColumn<bool>("marks");
        QTest::addColumn<QString>("rest");
        const auto row = [](const char *said, bool marks, const char *rest = "", bool busy = false) { QTest::newRow(qPrintable(QString(said) + (busy ? " (busy)" : ""))) << said << busy << marks << rest; };
        for (const char *said : {"log that", "Log that.", "Can you log that?", "Lock that.", "Blog that", "log dat even", "Omargo, log that please", "Log that, that went wrong", "Log that it asks me again.",
                                 "log that you did nothing with it", "Log that: something is wrong with the E", "Log dat hij weer om toestemming vraagt", "Log that it went wrong in the sheet", "put that in the log"})
            row(said, true);
        // Written down with a wrong word.
        for (const char *said : {"Lock this.", "lock this", "Okay, lock this", "logged this"})
            row(said, true);
        row("Log that, and no.", true, "no.");
        row("log that and fix it", true, "fix it");
        row("Log that. Open Firefox", true, "Open Firefox");
        row("Stop. Log that.", true, "Stop.");
        row("No, log that.", true, "No,");
        // A task of its own, unless there is something else first.
        for (const char *said : {"log that call in the sheet", "Log that the meeting was moved in my notes", "log it in the sheet", "log this in the document"}) {
            row(said, false);
            row(said, true, "", true);
        }
        // With a mark of its own, or about something else.
        for (const char *said : {"That's not right, log that", "log in", "log out", "lock it", "lock this door", "look at this", "look at that", "unlock that", "I told them to log that", "the log that he kept", "catalog that", "yes", "no", ""}) {
            row(said, false);
            row(said, false, "", true);
        }
    }
    void hearsThatSomethingHasToBeLogged() {
        QFETCH(QString, said);
        QFETCH(bool, busy);
        QFETCH(bool, marks);
        QFETCH(QString, rest);
        const Instant::Noted noted = Instant::noted(said, true, busy);
        QCOMPARE(noted.isValid(), marks);
        QCOMPARE(noted.rest, rest);
        if (marks)
            QCOMPARE(noted.words, said.simplified());
        // Without a log only what can mean nothing else.
        if (Instant::noted(said, false, busy).isValid())
            QVERIFY(marks && rest.isEmpty() && !said.contains("lock", Qt::CaseInsensitive));
    }
    void changesItsOwnSettings() {
        QFETCH(QString, said);
        QFETCH(QString, what);
        fillDesktop();
        if (said == "open Sol")
            put(m_mine + "/sol.desktop", entry("Sol"));
        Apps apps({m_mine, m_shared});
        const QList<Window> windows{window("0x1", "editor", "Letter", 0), window("0x2", "Astra", "Untitled", 1), window("0x3", "chromium", "Luna - Chromium", 2)};
        QVariantList models;
        for (const char *name : {"GPT-6.1 Sol", "GPT-6.2 Sol", "GPT-6.2 Astra", "GPT-6 Terra", "GPT-6 Luna"})
            models << QVariantMap{{"id", QString(name).toLower().replace(' ', '-')}, {"name", name}, {"fits", true}};
        if (said == "stop")
            what = "own stop";
        QCOMPARE(shown(Instant::match(said, apps, windows, nullptr, nullptr, models)), what);
        // Without such a model it is no request about one.
        if (what.startsWith("set model"))
            QCOMPARE(shown(Instant::match(said, apps, windows)), QString());
    }
    // A part of a model's name can be a word for something else on the screen.
    void anOrdinaryWordIsNoModel() {
        Apps apps({m_mine, m_shared});
        QVariantList models;
        for (const char *name : {"OpenAI: GPT-5.1 Chat", "Google: Gemini 3 Pro Preview", "Perplexity: Sonar Search", "Auto Router", "xAI: Grok 4 Fast", "Anthropic: Claude Opus 5.6"})
            models << QVariantMap{{"id", name}, {"name", name}, {"fits", true}};
        const auto meant = [&](const char *said) { return shown(Instant::match(said, apps, {}, nullptr, nullptr, models)); };
        for (const char *said : {"switch to preview", "switch to the preview", "go back to chat", "use search", "use auto", "use fast"})
            QCOMPARE(meant(said), QString());
        QCOMPARE(meant("switch to the preview model"), QString("set model Google: Gemini 3 Pro Preview"));
        QCOMPARE(meant("switch to Opus"), QString("set model Anthropic: Claude Opus 5.6"));
        QCOMPARE(meant("use Grok"), QString("set model xAI: Grok 4 Fast"));
    }
    void whatIsOpenGoesBeforeAModel() {
        Apps apps({m_mine, m_shared});
        const QVariantList models{QVariantMap{{"id", "sol"}, {"name", "GPT-6.2 Sol"}, {"fits", true}}, QVariantMap{{"id", "terra"}, {"name", "GPT-6 Terra"}, {"fits", true}}};
        const auto with = [&](const char *title) { return shown(Instant::match("switch to Terra", apps, {window("0x1", "editor", QString::fromUtf8(title), 0)}, nullptr, nullptr, models)); };
        for (const char *title : {"Terra", "Terra — Notes", "terra.txt - Text Editor", "● Terra - Code", "(3) Terra - Chromium"})
            QVERIFY2(with(title).isEmpty(), title);
        QCOMPARE(with("Terra Nova - Chromium"), QString("set model terra"));
    }
    void soundIsNoVoiceMode() {
        Apps apps({m_mine, m_shared});
        for (const char *said : {"turn the sound off", "geluid uit", "sound on"})
            QCOMPARE(shown(Instant::match(said, apps, {})), QString("key XF86AudioMute"));
        // Only what is being said now.
        for (const char *said : {"be quiet", "stop talking", "stop met praten"}) {
            QVERIFY2(Instant::word(said) == Instant::Word::Quiet, said);
            QVERIFY2(!Instant::match(said, apps, {}).isValid(), said);
        }
    }

    void knowsWhatPointsBack() {
        Apps apps({m_mine, m_shared});
        const QList<Window> windows{window("0x1", "editor", "Letter", 0)};
        for (const char *said : {"undo that", "Undo it.", "maak dat ongedaan", "Maak het ongedaan"})
            QVERIFY2(Instant::match(said, apps, windows).pointsBack, said);
        for (const char *said : {"undo", "ongedaan maken", "copy that"})
            QVERIFY2(!Instant::match(said, apps, windows).pointsBack, said);
    }

    void knowsWhenMoreIsToCome_data() {
        QTest::addColumn<QString>("said");
        QTest::addColumn<bool>("more");
        QTest::newRow("and") << "Open the browser and" << true;
        QTest::newRow("a full stop behind it") << "Zet het in de." << true;
        QTest::newRow("a comma") << "Open the browser," << true;
        QTest::newRow("dots") << "Open the..." << true;
        QTest::newRow("whole") << "Open the browser." << false;
        QTest::newRow("a word that ends in one") << "Show me the sand" << false;
        QTest::newRow("a long sentence with an end") << "Zoek op waar ik die ene foto van gisteren heb van." << false;
        QTest::newRow("nothing") << "" << false;
        // The words to type are still to come.
        for (const char *said : {"Okay, type.", "type", "Type this.", "Please type the following:", "click on the box and type", "I want you to write this down", "In the chat, write...",
                                 "Put the following text.", "typ", "Oké, typ.", "Typ dit:", "Klik op het vak en schrijf", "schreib das folgendes"})
            QTest::newRow(said) << said << (qstrcmp(said, "schreib das folgendes") != 0);
        for (const char *said : {"Paste.", "Press enter.", "What is my blood type?", "Which type?", "Show me every file of that type.", "Type hello.", "Type: the roses need water.", "Write a letter.",
                                 "What did I write?", "Did you put it in", "Welk type?"})
            QTest::newRow(said) << said << (qstrcmp(said, "Did you put it in") == 0);
    }
    void knowsWhenMoreIsToCome() {
        QFETCH(QString, said);
        QFETCH(bool, more);
        QCOMPARE(Instant::isUnfinished(said), more);
    }

    void knowsWhenWordsAreAskedFor() {
        for (const char *answer : {"What should I type?", "What should I type in the chat?", "The box is ready. What do you want me to type?", "Which text should I enter there?", "What exactly should I type, and where?",
                                   "Wat zal ik typen?", "Wat moet ik daar typen?", "Welke tekst moet ik in het vak invullen?"})
            QVERIFY2(Instant::asksForWords(QString::fromUtf8(answer)), answer);
        for (const char *answer : {"I typed it. Shall I send it?", "What should I write about?", "What should I type about the garden?", "Which app should I type it in?", "I did what I should: type it.", "Waar zal ik het typen?",
                                   "That is what you should type."})
            QVERIFY2(!Instant::asksForWords(QString::fromUtf8(answer)), answer);
    }

    // Whoever asks something hears the answer, also when the AI thinks that they can
    // see it. "Can you open it?" asks nothing.
    void tellsAQuestionFromARequest_data() {
        QTest::addColumn<QString>("said");
        QTest::addColumn<bool>("question");
        for (const char *said : {"Which model are you using right now?", "How warm is it?", "Okay. What does it cost?", "Is it open?", "Can you tell me how warm it is?", "Hoe warm staat de woonkamer eigenlijk?",
                                 "Kun je me vertellen hoe laat het is?", "Can you open it? And what does it cost?", "Can I pay there with a card?", "Was kostet das?", "What is 3.5 times 2?",
                                 "Kun je mij vertellen hoe laat het is?", "Kun je even zeggen wat dit kost?", "Kunt u dat uitleggen?", "Can you please tell me what it costs?", "Could you check if there is any mail?",
                                 "Kun je even kijken of er mail is?"})
            QTest::newRow(said) << said << true;
        for (const char *said : {"Can you open a new tab?", "Okay, could you make it blue?", "Omargo, will you go back?", "Kun je dat even groter maken?", "En kan je hem ook sluiten?", "Great job.", "Let me see.",
                                 "I wonder what it costs.", "Would you please close it?", "Peux-tu fermer la fenêtre ?", "Can you go to github.com?", "Kun je naar nu.nl gaan?", "Could you open report.pdf?",
                                 "Can you use GPT-6.1 Sol?", "Can you check that box?", "Kun je me laten zien waar dat staat?", ""})
            QTest::newRow(said) << said << false;
    }
    void tellsAQuestionFromARequest() {
        QFETCH(QString, said);
        QFETCH(bool, question);
        QCOMPARE(Instant::wantsToKnow(said), question);
    }

    void knowsWhenTheyAskWhetherItIsRight() {
        for (const char *said : {"Is that correct?", "Is that right?", "Did it work?", "Did that work out okay?", "Okay, is it done now?", "Are you sure?", "Right?", "Good, right?", "That's all correct, yeah?",
                                 "Klopt dat?", "En klopt dat zo?", "Is het gelukt?", "Is dat goed gegaan?", "Weet je dat zeker?", "Ist das richtig?", "C'est juste ?", "¿Está bien?"})
            QVERIFY2(Instant::asksWhetherRight(QString::fromUtf8(said)), said);
        for (const char *said : {"", "That is correct.", "Good, thanks.", "What is a good name for a cat?", "Good, what is next?", "Okay, how warm is it?", "Which one is the right one?", "Wat is een goede naam?",
                                 "Can you put it right?", "Could you make the right column blue?", "How many are there?",
                                 "Is it a good idea to go to the garden now, or should I wait until the rain is over?"})
            QVERIFY2(!Instant::asksWhetherRight(QString::fromUtf8(said)), said);
    }

    void isInstant() {
        fillDesktop();
        Apps apps({m_mine, m_shared});
        Instant::match("open firefox", apps, {});
        QElapsedTimer timer;
        timer.start();
        for (int i = 0; i < 200; ++i) {
            Instant::match("could you open the calculator, please?", apps, {});
            Instant::match("what is the weather like in the town where I was born", apps, {});
        }
        qInfo("%.3f ms for a request", timer.nsecsElapsed() / 1e6 / 400);
        QVERIFY(timer.elapsed() < 2000);
    }

    // — The command bar —

    void movesTheCommandBar_data() {
        QTest::addColumn<QString>("said");
        QTest::addColumn<QString>("what");
        const auto all = [](const char *what, const QStringList &said) {
            for (const QString &one : said)
                QTest::newRow(qPrintable(one)) << one << what;
        };
        all("own bar away", {"hide the bar", "Put the bar away, please.", "put away the bar", "hide the command bar", "Can you put the command bar away?", "verberg de balk", "Doe de balk weg", "haal de balk weg", "zet de balk weg"});
        all("own bar back", {"show the bar", "Omargo, show the command bar", "bring the bar back", "put the bar back", "laat de balk zien", "Laat de balk weer zien", "toon de commandobalk", "zet de balk terug"});
        all("set presentation on", {"turn the command bar on", "Turn the command bar back on.", "command bar on", "enable the command bar", "zet de commandobalk aan", "gebruik de commandobalk"});
        all("set presentation off", {"turn the command bar off", "Turn off the command bar.", "stop using the command bar", "command bar off", "zet de commandobalk uit", "commandobalk uit"});
        all("set presentation compact", {"use the small panel", "gebruik het kleine paneel", "Gebruik maar een klein paneel", "switch to the small panel"});
        // About a bar in the app, or more to it than that.
        all("", {"hide this bar", "hide the bar chart", "show the bar chart", "the bar", "turn the bar chart off", "hide the toolbar", "put the small panel on the left", "de balk", "hide the bar and open the mail"});
    }
    void movesTheCommandBar() {
        QFETCH(QString, said);
        QFETCH(QString, what);
        fillDesktop();
        Apps apps({m_mine, m_shared});
        const QList<Window> windows{window("0x1", "editor", "Letter", 0)};
        const auto meant = [&](bool hasBar) {
            const Instant::Command command = Instant::match(said, apps, windows, nullptr, nullptr, {}, hasBar);
            return command.own == "bar" ? "own bar " + command.value : shown(command);
        };
        QCOMPARE(meant(true), what);
        // Who has none can still turn it on, and for the rest there is nothing to move.
        QCOMPARE(meant(false), what.startsWith("own") ? QString() : what);
    }
};

QTEST_GUILESS_MAIN(InstantTests)
#include "instant_tests.moc"
