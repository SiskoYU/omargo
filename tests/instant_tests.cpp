#include <QtTest>

#include "apps.h"
#include "binds.h"
#include "fakes.h"
#include "gate.h"
#include "hyprland.h"
#include "input.h"
#include "instant.h"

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
        // What Omargo does itself, and an app by that name, come first.
        QCOMPARE(pressed("close window"), QString("close 0x1"));
        QCOMPARE(pressed("open firefox"), QString("open firefox.desktop"));
        QCOMPARE(pressed("make coffee"), QString());
        QCOMPARE(Instant::match("omarchy menu", apps, {}, nullptr, &binds).say, QString("Omarchy menu"));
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
        add("Wacht even.", Word::Wait);
        add("Hold on", Word::Wait);
        add("Ga verder.", Word::GoOn);
        add("Continue.", Word::GoOn);
        add("Ja, doe maar.", Word::Yes);
        add("Yes please", Word::Yes);
        add("No, don’t.", Word::No);
        add("Nee, dank je.", Word::No);
        add("Doe maar niet.", Word::No);
        add("Oké.", Word::Filler);
        add("Thank you!", Word::Filler);
        // More than the word, so it is about something.
        add("Stop the music", Word::None);
        add("Stop de muziek even", Word::None);
        add("Yes, but not that one", Word::None);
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
    }
    void knowsWhenMoreIsToCome() {
        QFETCH(QString, said);
        QFETCH(bool, more);
        QCOMPARE(Instant::isUnfinished(said), more);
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
};

QTEST_GUILESS_MAIN(InstantTests)
#include "instant_tests.moc"
