#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include "recorder.h"

namespace {

// Does what Omarchy's own command does, without a screen: the plain command begins a
// recording or ends the one that runs, --stop-recording only ends one and says where it is.
const char *const command = R"sh(#!/bin/sh
cd "$(dirname "$0")"
echo "$*" >> asked
case "$*" in
*--status*) [ -e dumb ] && exit 7; [ -e recording ]; exit $? ;;
*--stop-recording*)
  [ -e recording ] || exit 1
  [ -e stubborn ] || rm recording
  [ -e slow ] && sleep 1
  [ -e empty ] || echo film > film.mp4
  echo "something else first"; echo "$PWD/film.mp4" ;;
*) [ -e recording ] && { rm recording; exit; }
  [ -e broken ] || touch recording
  [ -e slow ] && sleep 1 ;;
esac
)sh";

} // namespace

class RecorderTests : public QObject {
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> directory;

    QString file(const char *name) const { return directory->filePath(name); }
    bool is(const char *name) const { return QFile::exists(file(name)); }
    void put(const char *name) const { QVERIFY(QFile(file(name)).open(QIODevice::WriteOnly)); }
    QStringList asked() const {
        QFile log(file("asked"));
        return log.open(QIODevice::ReadOnly) ? QString::fromUtf8(log.readAll()).split('\n', Qt::SkipEmptyParts) : QStringList();
    }
    Recorder::Outcome after(Recorder &recorder, const QString &own) {
        std::optional<Recorder::Outcome> outcome;
        recorder.run(own, [&](const Recorder::Outcome &one) { outcome = one; });
        [&] { QVERIFY(!outcome); QTRY_VERIFY(outcome.has_value()); }();
        return outcome.value_or(Recorder::Outcome{});
    }

private slots:
    void init() {
        directory = std::make_unique<QTemporaryDir>();
        QFile script(file("record"));
        QVERIFY(script.open(QIODevice::WriteOnly) && script.write(command) > 0);
        script.close();
        QVERIFY(script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    }

    void itBeginsAndEndsWhatItIsAskedTo() {
        Recorder recorder(file("record"));
        QCOMPARE(recorder.offers().size(), 5);
        Recorder::Outcome outcome = after(recorder, "record sound microphone");
        QVERIFY(outcome.ok && !outcome.already && outcome.file.isEmpty() && is("recording"));
        QCOMPARE(asked(), QStringList({"--status", "--fullscreen --with-desktop-audio --with-microphone-audio", "--status"}));
        // The same command once more would have ended it.
        outcome = after(recorder, "record");
        QVERIFY(!outcome.ok && outcome.already && is("recording"));
        QCOMPARE(outcome.error, QString("The screen is being recorded already."));
        outcome = after(recorder, "record stop");
        QVERIFY(outcome.ok && !is("recording"));
        QCOMPARE(outcome.file, QDir(directory->path()).canonicalPath() + "/film.mp4");
        outcome = after(recorder, "record stop");
        QVERIFY(!outcome.ok && outcome.already && !is("recording"));
        QCOMPARE(outcome.error, QString("The screen wasn't being recorded."));
        QCOMPARE(asked().filter("--stop-recording").size(), 1);
    }

    void onlyWithTheSoundThatIsAskedFor() {
        Recorder recorder(file("record"));
        for (const auto &[own, with] : {std::pair("record", "--fullscreen"), std::pair("record sound", "--fullscreen --with-desktop-audio"), std::pair("record microphone", "--fullscreen --with-microphone-audio")}) {
            QVERIFY(after(recorder, own).ok);
            QCOMPARE(asked().value(asked().size() - 2), QString(with));
            QVERIFY(after(recorder, "record stop").ok);
        }
    }

    // What it says is what is so, and not what it had asked for.
    void whatDidntWorkIsSaid() {
        Recorder recorder(file("record"), 300);
        put("broken");
        QCOMPARE(after(recorder, "record").error, QString("The recording didn't start."));
        QFile::remove(file("broken"));
        QVERIFY(after(recorder, "record").ok);
        put("stubborn");
        Recorder::Outcome outcome = after(recorder, "record stop");
        QVERIFY(!outcome.ok && outcome.file.isEmpty());
        QCOMPARE(outcome.error, QString("The recording didn't stop."));
        QFile::remove(file("stubborn"));
        // It has ended, and the file isn't there yet.
        put("slow");
        outcome = after(recorder, "record stop");
        QVERIFY(outcome.ok && outcome.file.isEmpty());
        QTRY_VERIFY(is("film.mp4"));
        QFile::remove(file("slow"));
        // Nor is there anything to show without one.
        QVERIFY(after(recorder, "record").ok);
        QFile::remove(file("film.mp4"));
        put("empty");
        outcome = after(recorder, "record stop");
        QVERIFY(outcome.ok && outcome.file.isEmpty());
        // Nobody knows how it is, so nothing is done.
        put("dumb");
        const qsizetype before = asked().size();
        QVERIFY(after(recorder, "record").error.contains("nothing was changed"));
        QCOMPARE(asked().size(), before + 1);
    }

    // Whoever stops it while it begins has none.
    void whatIsNotWantedAfterAllEnds() {
        Recorder recorder(file("record"));
        std::optional<Recorder::Outcome> outcome;
        const auto told = [&](const Recorder::Outcome &one) { outcome = one; };
        const auto never = [] { QFAIL("It has ended"); };
        // Before it began.
        recorder.run("record", told);
        recorder.giveUp(never);
        QTRY_VERIFY(outcome.has_value());
        QVERIFY(!outcome->ok && !is("recording"));
        QCOMPARE(asked(), QStringList{"--status"});
        // And while it did.
        put("slow");
        outcome.reset();
        recorder.run("record", told);
        QTRY_VERIFY(is("recording"));
        QVERIFY(!outcome);
        recorder.giveUp(never);
        QTRY_VERIFY(!is("recording"));
        QTRY_VERIFY(outcome.has_value());
        QFile::remove(file("slow"));
        // Once there is one, that is no longer what it is about.
        QVERIFY(after(recorder, "record").ok);
        recorder.giveUp(never);
        QTest::qWait(200);
        QVERIFY(is("recording"));
        QVERIFY(after(recorder, "record stop").ok);
        // One that doesn't end is told of.
        put("stubborn");
        put("slow");
        outcome.reset();
        int goingOn = 0;
        recorder.run("record", told);
        QTRY_VERIFY(is("recording"));
        recorder.giveUp([&] { ++goingOn; });
        QTRY_COMPARE(goingOn, 1);
        QVERIFY(is("recording"));
    }

    // Whoever quits Omargo right after "stop" still gets the whole recording.
    void whatIsBeingSavedIsSaved() {
        put("recording");
        put("slow");
        {
            Recorder recorder(file("record"));
            recorder.run("record stop", [](const Recorder::Outcome &) { QFAIL("There is nobody left to tell"); });
            QTRY_VERIFY(!is("recording"));
        }
        QVERIFY(!is("film.mp4"));
        QTRY_VERIFY(is("film.mp4"));
    }

    void withoutOmarchyThereIsNothingToOffer() {
        Recorder recorder("omarchy-that-isnt-there");
        QVERIFY(recorder.offers().isEmpty());
        QVERIFY(after(recorder, "record").error.contains("no program"));
    }
};

QTEST_GUILESS_MAIN(RecorderTests)
#include "recorder_tests.moc"
