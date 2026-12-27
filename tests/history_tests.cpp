#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <sys/stat.h>

#include "history.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

QByteArray read(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

int mode(const QString &path) {
    struct stat status {};
    return ::stat(QFile::encodeName(path).constData(), &status) == 0 ? status.st_mode & 0777 : -1;
}

QByteArray line(int number, int padding = 0) {
    return QJsonDocument(QJsonObject{{"time", "2027-01-02T03:04:05.006Z"}, {"kind", "step"},
                                     {"text", QString::number(number) + QString(padding, '.')}})
               .toJson(QJsonDocument::Compact) + '\n';
}

QString text(const QVariantList &entries, int index) { return entries.value(index).toMap().value("text").toString(); }

} // namespace

class HistoryTests : public QObject {
    Q_OBJECT

private slots:
    void keepsWhatHappened() {
        QTemporaryDir directory;
        const QString path = directory.filePath("omargo/history.jsonl");
        History history(path);
        QSignalSpy changed(&history, &History::changed);
        QCOMPARE(history.path(), path);
        QVERIFY(history.recent().isEmpty());

        history.add("request", "Zet het geluid\nzachter, één stapje");
        history.add("step", "Click \"Mute\"", "org.example.Mixer", "done");
        QCOMPARE(changed.size(), 2);
        const QVariantList entries = history.recent();
        QCOMPARE(entries.size(), 2);
        const QVariantMap newest = entries[0].toMap(), oldest = entries[1].toMap();
        QCOMPARE(newest.value("kind").toString(), "step");
        QCOMPARE(newest.value("text").toString(), "Click \"Mute\"");
        QCOMPARE(newest.value("app").toString(), "org.example.Mixer");
        QCOMPARE(newest.value("outcome").toString(), "done");
        QCOMPARE(oldest.value("text").toString(), QString::fromUtf8("Zet het geluid\nzachter, één stapje"));
        QCOMPARE(oldest.value("app").toString(), "");
        QVERIFY(qAbs(newest.value("time").toDateTime().secsTo(QDateTime::currentDateTime())) < 5);
        QCOMPARE(read(path).count('\n'), 2);
        QCOMPARE(history.recent(1).size(), 1);
        QCOMPARE(history.recent(0).size(), 0);
    }

    void isForNobodyElse() {
        QTemporaryDir directory;
        const mode_t mask = ::umask(0);
        History history(directory.filePath("omargo/history.jsonl"));
        history.add("request", "Hello");
        ::umask(mask);
        QCOMPARE(mode(directory.filePath("omargo")), 0700);
        QCOMPARE(mode(history.path()), 0600);
        history.clear();
        QCOMPARE(mode(history.path()), 0600);
    }

    void livesInTheStateFolder() {
        QTemporaryDir directory;
        const QByteArray before = qgetenv("XDG_STATE_HOME");
        qputenv("XDG_STATE_HOME", directory.path().toUtf8());
        QDir(directory.path()).mkdir("omargo");
        QFile::setPermissions(directory.filePath("omargo"), QFile::Permissions(0x7755));
        const History history;
        before.isNull() ? qunsetenv("XDG_STATE_HOME") : qputenv("XDG_STATE_HOME", before);
        QCOMPARE(history.path(), directory.filePath("omargo/history.jsonl"));
        QCOMPARE(mode(directory.filePath("omargo")), 0700);
        QVERIFY(!QFile::exists(history.path()));
    }

    void canBeOffAndEmptied() {
        QTemporaryDir directory;
        History history(directory.filePath("history.jsonl"));
        QSignalSpy changed(&history, &History::changed);
        history.clear();
        history.setEnabled(false);
        history.add("request", "Hello");
        QCOMPARE(changed.size(), 0);
        QVERIFY(!QFile::exists(history.path()));

        history.setEnabled(true);
        history.add("request", "Hello");
        history.setEnabled(false);
        QCOMPARE(history.recent().size(), 1);
        history.clear();
        QCOMPARE(changed.size(), 2);
        QVERIFY(history.recent().isEmpty());
        QCOMPARE(QFileInfo(history.path()).size(), 0);
    }

    void skipsDamagedLines() {
        QTemporaryDir directory;
        const QString path = directory.filePath("history.jsonl");
        write(path, line(1) + "{\"time\": \"2027-01-0\n" + QByteArray("\0\xff\xfe\n", 4) + "[1, 2]\n{}\n\n" + line(2)
                        + line(3).left(20));
        History history(path);
        QVariantList entries = history.recent();
        QCOMPARE(entries.size(), 2);
        QCOMPARE(text(entries, 0), "2");
        QCOMPARE(text(entries, 1), "1");

        // The half line at the end doesn't take the next one with it.
        history.add("step", "4");
        entries = history.recent();
        QCOMPARE(entries.size(), 3);
        QCOMPARE(text(entries, 0), "4");
        QCOMPARE(history.recent(2).size(), 2);
    }

    void readsLinesAcrossBlocks() {
        QTemporaryDir directory;
        const QString path = directory.filePath("history.jsonl");
        QByteArray contents;
        // From a few bytes to more than the 64 KB that is read at a time.
        for (int i = 0; i < 60; ++i)
            contents += line(i, i * i * 40);
        write(path, contents);
        const History history(path);
        const QVariantList entries = history.recent();
        QCOMPARE(entries.size(), 60);
        for (int i = 0; i < 60; ++i)
            QCOMPARE(text(entries, i), QString::number(59 - i) + QString((59 - i) * (59 - i) * 40, '.'));
    }

    void isCutBackAtTheStart() {
        QTemporaryDir directory;
        const QString path = directory.filePath("history.jsonl");
        QByteArray contents;
        for (int i = 0; i < 12000; ++i)
            contents += line(i, 40);
        QVERIFY(contents.size() > 1024 * 1024);
        write(path, contents);
        QFile::setPermissions(path, QFile::Permissions(0x6644));

        History history(path);
        QCOMPARE(read(path).count('\n'), 2000);
        QCOMPARE(mode(path), 0600);
        QVERIFY(read(path).startsWith(line(10000, 40)));
        QVERIFY(read(path).endsWith(line(11999, 40)));
        history.add("step", "the newest");
        QCOMPARE(text(history.recent(), 0), "the newest");
        QCOMPARE(QDir(directory.path()).entryList(QDir::Files).size(), 1);
    }

    void isLeftAloneWhileItIsSmall() {
        QTemporaryDir directory;
        const QString path = directory.filePath("history.jsonl");
        QByteArray contents;
        for (int i = 0; i < 5000; ++i)
            contents += line(i);
        QVERIFY(contents.size() < 1024 * 1024);
        write(path, contents);
        const History history(path);
        QCOMPARE(read(path), contents);
        QCOMPARE(history.recent().size(), 200);
    }

    void survivesAFolderItCannotWrite() {
        QTemporaryDir directory;
        write(directory.filePath("omargo"), "in the way");
        History history(directory.filePath("omargo/history.jsonl"));
        QSignalSpy changed(&history, &History::changed);
        history.add("request", "Hello");
        QCOMPARE(changed.size(), 0);
        QVERIFY(history.recent().isEmpty());
    }

    void recentIsQuick() {
        QTemporaryDir directory;
        const QString path = directory.filePath("history.jsonl");
        QByteArray contents;
        for (int i = 0; i < 9000; ++i)
            contents += line(i, 30);
        write(path, contents);
        const History history(path);
        QBENCHMARK {
            QCOMPARE(history.recent().size(), 200);
        }
    }
};

QTEST_GUILESS_MAIN(HistoryTests)
#include "history_tests.moc"
