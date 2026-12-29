#include <QTemporaryDir>
#include <QtTest>

#include "debuglog.h"

class DebugLogTests : public QObject {
    Q_OBJECT

    static QString read(const QString &path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
    }
    // What stands under the explanation at the top.
    static QStringList lines(const DebugLog &log) {
        QStringList found;
        for (const QString &line : read(log.path()).section("which step it is about.", 1).split('\n'))
            if (line.startsWith('#') || line.startsWith("====") || line.startsWith("        "))
                found << line;
        return found;
    }

private slots:
    void isOffUntilAsked() {
        QTemporaryDir folder;
        DebugLog log(folder.path() + "/debug");
        QVERIFY(!log.isOn());
        log.add(DebugLog::You, "asked: %1", {"open the mail"});
        log.addStep("did it");
        log.mark();
        QVERIFY(!QFileInfo::exists(folder.path() + "/debug"));
        QVERIFY(log.path().isEmpty());
    }

    void writesInOrder() {
        QTemporaryDir folder;
        QString path;
        {
            DebugLog log(folder.path() + "/debug");
            log.set(true, {"Omargo 1.0", "AI: codex"});
            log.addRequest("asked: %1", {"open the mail"});
            log.addStep("did step 1 of 1 in %1: “%2”", {"mail\nclient", "50% %1 off"});
            path = log.path();
            const QStringList all = lines(log);
            QCOMPARE(all.size(), 2);
            static const QRegularExpression first("^#1 +\\d\\d:\\d\\d:\\d\\d\\.\\d{3}  you     asked: open the mail$");
            QVERIFY2(first.match(all[0]).hasMatch(), qPrintable(all[0]));
            // One line each, and what comes from elsewhere stays as it is.
            QVERIFY2(all[1].endsWith("omargo  did step 1 of 1 in mail client: “50% %1 off”"), qPrintable(all[1]));
            QVERIFY(!(QFileInfo(path).permissions() & (QFile::ReadGroup | QFile::WriteGroup | QFile::ReadOther | QFile::WriteOther)));
            QVERIFY(!(QFileInfo(folder.path() + "/debug").permissions() & (QFile::ReadGroup | QFile::ReadOther | QFile::ExeOther)));
        }
        const QString text = read(path);
        QVERIFY(text.startsWith("Omargo debug log\nStarted 2"));
        QVERIFY(text.contains("Omargo 1.0\nAI: codex\n") && text.contains("READ IT BEFORE YOU SHARE IT"));
        QVERIFY(text.contains("Omargo quit."));
    }

    void aSessionIsAFile() {
        QTemporaryDir folder;
        DebugLog log(folder.path());
        QSignalSpy changed(&log, &DebugLog::changed);
        log.set(true, {"Speed: fast"});
        const QString first = log.path();
        // How it is set up can change on the way.
        log.set(true, {"Speed: fast"});
        QVERIFY(lines(log).isEmpty());
        log.set(true, {"Speed: calm"});
        QVERIFY(lines(log).last().endsWith("you     changed how it is set up: Speed: calm"));
        log.set(false);
        QVERIFY(!log.isOn() && log.path() == first && read(first).contains("turned off"));
        log.addStep("did it");
        QCOMPARE(lines(log).size(), 1);
        log.set(true);
        QVERIFY(log.path() != first);
        QVERIFY(changed.size() >= 3);
        // The old ones go in the end, and nobody else's files.
        QFile mine(folder.path() + "/notes.log");
        QVERIFY(mine.open(QIODevice::WriteOnly));
        for (int i = 0; i < 12; ++i) {
            log.set(false);
            log.set(true);
        }
        QCOMPARE(QDir(folder.path()).entryList({"omargo-debug-*"}).size(), DebugLog::keptFiles);
        QVERIFY(!QFile::exists(first) && QFile::exists(mine.fileName()));
        // Another start finds the newest.
        QCOMPARE(DebugLog(folder.path()).path(), log.path());
        // Thrown away while it is on, it goes on in a new one.
        log.clear();
        QVERIFY(log.isOn());
        QCOMPARE(QDir(folder.path()).entryList({"omargo-debug-*"}).size(), 1);
        log.set(false);
        log.clear();
        QVERIFY(QDir(folder.path()).entryList({"omargo-debug-*"}).isEmpty() && log.path().isEmpty() && mine.exists());
    }

    void goesOnInTheNext() {
        QTemporaryDir folder;
        DebugLog log(folder.path(), 3000);
        log.set(true, {"Omargo 1.0"});
        const QString first = log.path();
        for (int i = 0; i < 40; ++i)
            log.add(DebugLog::Omargo, "looked, in 40 ms: editor in front, 23 controls");
        QVERIFY(log.path() != first);
        QVERIFY(read(first).contains("goes on in the next one") && QFileInfo(first).size() < 4000);
        QVERIFY(read(log.path()).contains("Omargo 1.0"));
        QVERIFY(lines(log).last().startsWith("#40"));
    }

    void saysWhenItCannotWrite() {
        QTemporaryDir folder;
        QFile inTheWay(folder.path() + "/debug");
        QVERIFY(inTheWay.open(QIODevice::WriteOnly));
        DebugLog log(folder.path() + "/debug");
        log.set(true);
        QVERIFY(log.isOn() && log.problem().contains("can't write"));
        log.addStep("did it");
        log.set(false);
        QVERIFY(log.problem().isEmpty());
    }

    void aMarkPointsBack() {
        QTemporaryDir folder;
        DebugLog log(folder.path());
        QSignalSpy marked(&log, &DebugLog::markedChanged);
        log.set(true);
        log.mark();
        QVERIFY(read(log.path()).contains("==== MARK 1 ====") && read(log.path()).contains("nothing had been done yet"));
        log.addRequest("asked: %1", {"turn on dark mode"});
        log.addStep("did step 1 of 1 in settings: %1", {"Click “Light”"});
        log.add(DebugLog::Ai, "answered: %1", {"It is dark now."});
        log.mark("Dat klopt niet");
        const QString last = read(log.path()).section("==== MARK 2 ====", 1);
        QVERIFY2(last.contains("said “Dat klopt niet”"), qPrintable(last));
        QVERIFY(QRegularExpression("It is about  #3 \\(\\d\\d:\\d\\d:\\d\\d\\.\\d{3}, \\d+\\.\\d s earlier\\): did step 1 of 1 in settings: Click “Light”").match(last).hasMatch());
        QVERIFY(QRegularExpression("The request  #2 .*: asked: turn on dark mode").match(last).hasMatch());
        QCOMPARE(log.marked(), 2);
        QVERIFY(marked.size() >= 2);
    }

    // "Log that" is a request as well, and not the one that went wrong.
    void aMarkThatIsAskedForPointsPastItself() {
        QTemporaryDir folder;
        DebugLog log(folder.path());
        log.set(true);
        log.addRequest("asked: %1", {"turn on dark mode"});
        log.addStep("did step 1 of 1 in settings: %1", {"Click “Light”"});
        log.addRequest("asked: %1", {"can you put that in your log?"});
        log.mark("can you put that in your log?", true);
        const QString last = read(log.path()).section("==== MARK 1 ====", 1);
        QVERIFY2(QRegularExpression("It is about  #2 .*: did step 1 of 1 in settings: Click “Light”").match(last).hasMatch(), qPrintable(last));
        QVERIFY2(QRegularExpression("The request  #1 .*: asked: turn on dark mode").match(last).hasMatch(), qPrintable(last));
    }

    // Nor back to what was taken away in the meantime.
    void aMarkDoesntBringBackWhatWasCleared() {
        QTemporaryDir folder;
        DebugLog log(folder.path());
        log.set(true);
        log.addRequest("asked: %1", {"turn on dark mode"});
        log.addRequest("asked: %1", {"that went wrong, keep a note of it"});
        log.clear();
        log.mark("that went wrong, keep a note of it", true);
        QVERIFY(read(log.path()).contains("nothing in this log") && !read(log.path()).contains("dark mode"));
    }

    void isAComplaint_data() {
        QTest::addColumn<QString>("said");
        QTest::addColumn<QString>("is");
        const auto row = [](const char *said, const char *is) { QTest::newRow(said) << QString::fromUtf8(said) << QString::fromUtf8(is); };
        for (const char *whole : {"That's not right", "that is not right", "That’s wrong", "this isn't what I asked", "that is not what i meant", "it didn't work", "That's not it",
                                  "Dat klopt niet", "dat klopt nog steeds niet", "Dat is niet goed", "dat is fout", "Dat is niet wat ik bedoelde", "dat ging mis", "het werkt niet", "je doet het verkeerd",
                                  "Wrong", "fout", "verkeerd", "Das stimmt nicht", "das ist falsch", "C'est faux", "eso no está bien", "esto está mal", "you did it wrong"})
            row(whole, QByteArray(whole).replace("’", "'").constData());
        row("No, that's not right, I meant the other one.", "that's not right");
        row("Nee, dat klopt niet. Het moet blauw zijn", "dat klopt niet");
        row("Omargo, dat klopt niet!", "dat klopt niet");
        row("Fout! Doe het nog eens", "Fout");
        row("Okay, that's not right. Can you log that?", "that's not right");
        for (const char *first : {"Okay", "ok", "Well", "yeah", "Yes", "hmm", "ja", "nou", "Oké", "goed"})
            row(QByteArray(first) + ", dat klopt niet", "dat klopt niet");
        for (const char *no : {"", "open the mail", "Is it true that that's not right", "that's not right-aligned", "that's right", "dat klopt", "dat klopt niet-roken bord", "that is good", "wrong way sign on the map",
                               "Fouten zoeken in dit document", "eso está bien", "is dat niet goed", "that's nothing", "Verkeerd bezorgde pakketten opzoeken", "no", "stop",
                               "okay", "Yes, that's right", "ja, dat is goed", "Goed, dat klopt", "well done"})
            row(no, "");
    }
    void isAComplaint() {
        QFETCH(QString, said);
        QTEST(DebugLog::complaint(said), "is");
    }

    void takesSecretsOut_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QStringList>("gone");
        QTest::addColumn<QStringList>("stays");
        const auto row = [](const char *name, const char *text, const QStringList &gone, const QStringList &stays = {}) { QTest::newRow(name) << QString::fromUtf8(text) << gone << stays; };
        row("password", "log in as anna with password hunter2 please", {"hunter2"}, {"log in", "please"});
        row("password is", "my password is correcthorse", {"correcthorse"});
        row("signs in it", "log in, my password is correct,horse and go on", {"correct", "horse"}, {"log in"});
        row("a semicolon in it", "password: Zon;maan!", {"Zon", "maan"});
        row("a sign first", "password: ,hunter", {"hunter"});
        row("a comma behind it", "my password is correcthorse, please open the mail", {"correcthorse"}, {"please open the mail"});
        row("more words with signs", "the password is correct horse,battery", {"correct", "horse", "battery"});
        row("wachtwoord", "het wachtwoord: \"Geheim!23\" hoort erbij", {"Geheim!23"}, {"hoort erbij"});
        row("pin", "mijn pincode is 4821", {"4821"});
        row("option", "mysql --password=s3cret -u me", {"s3cret"}, {"mysql", "-u me"});
        row("a field", "Click “Password” in browser", {}, {"Click “Password” in browser"});
        row("a word", "where do I change my password", {}, {"where do I change my password"});
        row("e-mail", "write to anna.de-vries+work@mail.example.co.uk today", {"anna", "example"}, {"write to", "today"});
        row("web address", "https://me:pw@shop.example/cart?session=abc123#x done", {"pw", "me:", "session", "abc123"}, {"shop.example/cart", "done"});
        row("key", "use sk-proj-Abc123def456ghi789 here", {"Abc123def456"}, {"use", "here"});
        row("github", "ghp_16C7e42F292c6912E7710c838347Ae178B4a", {"16C7e42F292c"});
        row("jwt", "Bearer eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxMjM0In0.abc-DEF_123", {"eyJhbGci", "abc-DEF"});
        row("long and odd", "the code A8f3kLm92QxZ7bTn4RwYp0s1 is new", {"A8f3kLm92QxZ7bTn4RwYp0s1"}, {"the code", "is new"});
        row("card", "pay with 4111 1111 1111 1111 now", {"4111", "1111"}, {"pay with", "now"});
        row("iban", "to NL91 ABNA 0417 1643 00 today", {"ABNA", "0417", "NL91"}, {"today"});
        row("telephone", "call +31 (0)6-1234 5678 or 06-12345678", {"1234", "5678"}, {"call", "or"});
        row("date of birth", "born 24-03-1986", {"1986"}, {"born"});
        row("small numbers", "row 14 of 200, 3 windows, page 12345", {}, {"row 14 of 200, 3 windows, page 12345"});
        row("a file", "Open org.gnome.TextEditor and ~/Documents/plan-2026-final-version.odt", {}, {"org.gnome.TextEditor", "plan-2026-final-version.odt"});
        row("somebody's folder", "Open /home/anna/Documents/plan.odt", {"anna"}, {"~/Documents/plan.odt"});
    }
    void takesSecretsOut() {
        QFETCH(QString, text);
        QFETCH(QStringList, gone);
        QFETCH(QStringList, stays);
        const QString plain = DebugLog::withoutSecrets(text);
        for (const QString &secret : gone)
            QVERIFY2(!plain.contains(secret), qPrintable(plain));
        for (const QString &words : stays)
            QVERIFY2(plain.contains(words), qPrintable(plain));
    }

    void theUsersOwnFolderIsLeftOut() { QCOMPARE(DebugLog::withoutSecrets("Open " + QDir::homePath() + "/notes.txt"), QString("Open ~/notes.txt")); }

    // Whoever quotes a part of it needn't begin at the beginning.
    void aPartOfItStaysOutToo() {
        QTemporaryDir folder;
        DebugLog log(folder.path());
        log.set(true, {"Omargo 1.0"});
        log.keepOut("Dear Anna, thanks for your letter. My salary is now 5200 euros and I am moving out.");
        log.keepOut("Kerkstraat 12, Amsterdam");
        log.add(DebugLog::Ai, "answered: %1", {"I wrote that your salary is now 5200 euros and I am moving out."});
        log.add(DebugLog::Ai, "answered: %1", {"You live at Kerkstraat 12."});
        log.add(DebugLog::Ai, "answered: %1", {"Thanks for asking, and it is now done."});
        QStringList all = lines(log);
        QVERIFY2(!all[0].contains("salary") && !all[0].contains("5200") && !all[0].contains("moving") && all[0].contains("I wrote that your"), qPrintable(all[0]));
        QVERIFY2(!all[1].contains("Kerkstraat"), qPrintable(all[1]));
        QVERIFY2(all[2].endsWith("Thanks for asking, and it is now done."), qPrintable(all[2]));
        // Throwing the files away while it is on forgets nothing of that, nor what
        // stands at the top.
        log.clear();
        QVERIFY(log.isOn());
        log.add(DebugLog::Ai, "answered: %1", {"Your salary is now 5200 euros."});
        QFile file(log.path());
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QString now = QString::fromUtf8(file.readAll());
        QVERIFY2(now.contains("Omargo 1.0") && !now.contains("salary is now"), qPrintable(now));
        log.set(true, {"Omargo 1.0"});
        QVERIFY(!lines(log).join('\n').contains("changed how it is set up"));
    }
    void aMarkIsAboutTheAnswerWhenNothingWasDone() {
        QTemporaryDir folder;
        DebugLog log(folder.path());
        const auto about = [&] {
            log.mark("that's not right");
            const QStringList all = lines(log);
            for (auto line = all.rbegin(); line != all.rend(); ++line)
                if (line->contains("It is about"))
                    return *line;
            return QString();
        };
        log.set(true);
        QVERIFY(about().contains("nothing had been done yet"));
        log.addRequest("asked: %1", {"tick the box"});
        log.addStep("did step 1 of 1");
        QVERIFY(about().contains("did step 1 of 1"));
        log.addRequest("asked: %1", {"how many birds are there"});
        QVERIFY2(about().contains("did nothing since the request"), qPrintable(about()));
        log.add(DebugLog::Ai, "answered: %1", {"Three."});
        QVERIFY2(about().contains("answered: Three."), qPrintable(about()));
    }
    void aPrivateAppHasNoName() {
        QTemporaryDir folder;
        DebugLog log(folder.path());
        log.neverName({"org.keepassxc.KeePassXC", "KeePassXC", "Proton Pass", "app"});
        log.set(true);
        log.addStep("%1", {"Go to keepassxc, Proton-Pass, ProtonPass and an app that isn't Protonpasses"});
        QVERIFY2(lines(log).last().endsWith("Go to ‹private app›, ‹private app›, ‹private app› and an app that isn't Protonpasses"), qPrintable(lines(log).last()));
    }

    void aPrivateNameInWhatIsKeptOut() {
        QTemporaryDir folder;
        DebugLog log(folder.path());
        log.neverName({"org.signal.Signal", "Signal"});
        log.set(true);
        log.keepOut("Bad signal, Anna");
        log.keepOut("Ann Lee – Signal");
        log.addStep("%1", {"I typed Bad signal, Anna in Remarks."});
        log.addStep("%1", {"You were in Ann Lee – Signal."});
        const QStringList all = lines(log);
        QVERIFY2(all[0].endsWith("I typed ‹16 letters› in Remarks."), qPrintable(all[0]));
        QVERIFY2(!all[1].contains("Lee") && !all[1].contains("Signal"), qPrintable(all[1]));
    }

    void whatIsKeptOutStaysOut() {
        QTemporaryDir folder;
        DebugLog log(folder.path());
        const QString letter = "Dear Sam, the results of the test came in this morning and they are not what we hoped for.";
        log.keepOut("nothing is kept while it is off");
        log.set(true);
        for (const QString &text : {QString("Lovelace"), letter, QString("Ada Lovelace"), QString("no"), QString("it  holds\nthis")})
            log.keepOut(text);
        log.addStep("didn't do it: %1", {"\"Ada Lovelace\" isn't \"lovelace\""});
        log.addStep("didn't do it: %1", {"it holds \"" + letter.left(40) + "…\" now"});
        log.addStep("asks you: %1", {"Send “" + letter.toUpper() + "” to nobody?"});
        log.addStep("asks you: %1", {"it holds this"});
        log.addStep("asks you: %1", {"Lovelaces and McLovelace, nothing is kept"});
        const QStringList all = lines(log);
        QVERIFY2(all[0].endsWith("\"‹12 letters›\" isn't \"‹8 letters›\""), qPrintable(all[0]));
        QVERIFY2(all[1].endsWith("it holds \"‹40 letters›…\" now"), qPrintable(all[1]));
        QVERIFY2(!all[2].contains("SAM", Qt::CaseInsensitive) && all[2].endsWith("” to nobody?"), qPrintable(all[2]));
        QVERIFY2(all[3].endsWith("asks you: ‹13 letters›"), qPrintable(all[3]));
        QVERIFY2(all[4].endsWith("Lovelaces and McLovelace, nothing is kept"), qPrintable(all[4]));
        // As long as it takes, and no longer.
        QCOMPARE(lines(log).size(), 5);
        log.add(DebugLog::Ai, "answered: %1", {QString("word ").repeated(200)});
        QVERIFY(lines(log).last().size() < 400 && lines(log).last().contains("letters)"));
    }
};

QTEST_GUILESS_MAIN(DebugLogTests)
#include "debuglog_tests.moc"
