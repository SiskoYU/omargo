#include <QTemporaryDir>
#include <QtTest>

#include "browsers.h"

class BrowsersTests : public QObject {
    Q_OBJECT

    static void write(const QString &path, const QByteArray &text) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(text);
    }
    static QByteArray read(const QString &path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("nothing");
    }

private slots:
    void init() {
        m_directory = std::make_unique<QTemporaryDir>();
        QDir(m_directory->path()).mkpath("bin");
        QDir(m_directory->path()).mkpath("config");
        m_places = {m_directory->path() + "/config", {m_directory->path() + "/bin"}};
        m_flags = m_places.config + "/chromium-flags.conf";
    }

    void onlyWithALauncherThatReadsThem() {
        QVERIFY(!Browsers(m_places).available());
        write(m_directory->path() + "/bin/chromium", "#!/bin/sh\nexec /opt/chromium \"$@\"\n");
        QVERIFY(!Browsers(m_places).available());
        write(m_directory->path() + "/bin/chromium", "#!/bin/sh\nexec /opt/chromium $(cat ~/.config/chromium-flags.conf) \"$@\"\n");
        write(m_directory->path() + "/bin/brave", "#!/bin/sh\nexec /opt/brave $(cat ~/.config/brave-flags.conf) \"$@\"\n");
        const Browsers browsers(m_places);
        QVERIFY(browsers.available() && !browsers.telling());
        QCOMPARE(browsers.names(), QString("Chromium, Brave"));
        // Looking changes nothing.
        QVERIFY(!QFile::exists(m_flags));
    }

    void onAndOffLeavesTheRestAlone_data() {
        QTest::addColumn<QByteArray>("before");
        QTest::addColumn<QByteArray>("on");
        QTest::newRow("some") << QByteArray("# mine\n--ozone-platform=wayland\n\n--password-store=basic\n")
                              << QByteArray("# mine\n--ozone-platform=wayland\n\n--password-store=basic\n--force-renderer-accessibility\n");
        QTest::newRow("no end of line") << QByteArray("--incognito") << QByteArray("--incognito\n--force-renderer-accessibility\n");
        QTest::newRow("turned off by hand") << QByteArray("#--force-renderer-accessibility\n") << QByteArray("#--force-renderer-accessibility\n--force-renderer-accessibility\n");
    }
    void onAndOffLeavesTheRestAlone() {
        QFETCH(QByteArray, before);
        QFETCH(QByteArray, on);
        write(m_directory->path() + "/bin/chromium", "chromium-flags.conf");
        write(m_flags, before);
        QVERIFY(QFile::setPermissions(m_flags, QFile::ReadOwner | QFile::WriteOwner));
        Browsers browsers(m_places);
        browsers.set(true);
        QVERIFY(browsers.telling() && browsers.problem().isEmpty());
        QCOMPARE(read(m_flags), on);
        browsers.set(true);
        QCOMPARE(read(m_flags), on);
        QCOMPARE(QFile::permissions(m_flags) & (QFile::ReadGroup | QFile::ReadOther), QFile::Permissions());
        browsers.set(false);
        QVERIFY(!browsers.telling());
        QCOMPARE(read(m_flags).trimmed(), before.trimmed());
    }

    // In a line of the user's own it counts as well, and stays theirs.
    void oneAmongOthersCounts_data() {
        QTest::addColumn<QByteArray>("line");
        QTest::newRow("among others") << QByteArray("--incognito --force-renderer-accessibility --ozone-platform=wayland");
        QTest::newRow("with how much") << QByteArray("--force-renderer-accessibility=complete");
    }
    void oneAmongOthersCounts() {
        QFETCH(QByteArray, line);
        write(m_directory->path() + "/bin/chromium", "chromium-flags.conf");
        write(m_flags, line + '\n');
        Browsers browsers(m_places);
        QVERIFY(browsers.telling());
        browsers.set(false);
        QVERIFY2(browsers.problem().contains("chromium-flags.conf"), qPrintable(browsers.problem()));
        QVERIFY(browsers.telling());
        QCOMPARE(read(m_flags), line + '\n');
    }

    // On adds it where it wasn't, so off takes it out there and nowhere else.
    void whatWasThereBeforeStays() {
        write(m_directory->path() + "/bin/chromium", "chromium-flags.conf");
        write(m_directory->path() + "/bin/brave", "brave-flags.conf");
        const QString other = m_places.config + "/brave-flags.conf";
        const QByteArray mine = "--force-renderer-accessibility\n--incognito\n";
        write(m_flags, mine);
        write(other, "--incognito\n");
        {
            Browsers browsers(m_places);
            QVERIFY(!browsers.telling());
            browsers.set(true);
            QVERIFY(browsers.telling());
        }
        // Omargo may have been started again meanwhile.
        Browsers browsers(m_places);
        browsers.set(false);
        QVERIFY(!browsers.telling());
        QCOMPARE(read(other), QByteArray("--incognito\n"));
        QCOMPARE(read(m_flags), mine);
        QVERIFY2(browsers.problem().contains("chromium-flags.conf") && !browsers.problem().contains("brave"), qPrintable(browsers.problem()));
        // Once there is nothing of Omargo's own left, there is no list of it either.
        QVERIFY(!QFile::exists(m_places.config + "/omargo/browsers"));
    }

    // Each of them has something of its own to say.
    void everyProblemIsTold() {
        write(m_directory->path() + "/bin/chromium", "chromium-flags.conf");
        write(m_directory->path() + "/bin/brave", "brave-flags.conf");
        write(m_flags, "--incognito --force-renderer-accessibility\n");
        write(m_places.config + "/brave-flags.conf", "--force-renderer-accessibility=complete\n");
        Browsers browsers(m_places);
        browsers.set(false);
        QVERIFY2(browsers.problem().contains("chromium-flags.conf") && browsers.problem().contains("brave-flags.conf"), qPrintable(browsers.problem()));
    }

    void aLinkStaysALink() {
        write(m_directory->path() + "/bin/chromium", "chromium-flags.conf");
        const QString real = m_directory->path() + "/dotfiles.conf";
        write(real, "--incognito\n");
        QVERIFY(QFile::link(real, m_flags));
        Browsers(m_places).set(true);
        QVERIFY(QFileInfo(m_flags).isSymLink());
        QVERIFY(read(real).contains("--force-renderer-accessibility"));
    }

    void saysWhatWentWrong() {
        write(m_directory->path() + "/bin/chromium", "chromium-flags.conf");
        write(m_flags, "--incognito\n");
        QVERIFY(QFile::setPermissions(m_flags, QFile::Permissions()));
        if (QFile(m_flags).open(QIODevice::ReadOnly))
            QSKIP("whoever runs this may read everything");
        Browsers browsers(m_places);
        browsers.set(true);
        QVERIFY(browsers.problem().contains("chromium-flags.conf") && !browsers.telling());
        QVERIFY(QFile::setPermissions(m_flags, QFile::ReadOwner | QFile::WriteOwner));
        QCOMPARE(read(m_flags), QByteArray("--incognito\n"));
    }

private:
    std::unique_ptr<QTemporaryDir> m_directory;
    Browsers::Places m_places;
    QString m_flags;
};

QTEST_GUILESS_MAIN(BrowsersTests)
#include "browsers_tests.moc"
