#include <QtTest>

#include <QFontDatabase>
#include <QPainter>

#include <algorithm>

#include "reader.h"

namespace {

struct Look {
    const char *name;
    const char *page;
    const char *button;
    const char *ink;
    enum Shape { Filled, Outlined, Bare } shape;
};

const QList<Look> looks{
    {"dark on light", "#ffffff", "#e6e6e6", "#202020", Look::Filled},
    {"light on dark", "#1e1e2e", "#313244", "#cdd6f4", Look::Filled},
    {"white on blue, on a light page", "#fafafa", "#3584e4", "#ffffff", Look::Filled},
    {"white on red, on a dark page", "#1a1b26", "#c01c28", "#ffffff", Look::Filled},
    {"dark on yellow, on a dark page", "#222222", "#f9e2af", "#1e1e2e", Look::Filled},
    {"a line around it, dark", "#1a1b26", "#1a1b26", "#a9b1d6", Look::Outlined},
    {"a line around it, light", "#ffffff", "#ffffff", "#303030", Look::Outlined},
    {"grey words on white", "#ffffff", "#ffffff", "#6b6b6b", Look::Bare},
    {"grey words on black", "#101010", "#101010", "#8a8a8a", Look::Bare},
};

QFont font(int pixels, const QString &family = {}) {
    QFont font = family.isEmpty() ? QFontDatabase::systemFont(QFontDatabase::GeneralFont) : QFont(family);
    font.setPixelSize(pixels);
    return font;
}

void drawButton(QPainter &painter, const QRect &box, const QString &label, const Look &look) {
    painter.setPen(look.shape == Look::Outlined ? QPen(QColor(look.ink)) : QPen(Qt::NoPen));
    painter.setBrush(look.shape == Look::Filled ? QBrush(QColor(look.button)) : QBrush(Qt::NoBrush));
    if (look.shape != Look::Bare)
        painter.drawRoundedRect(QRectF(box).adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);
    painter.setPen(QColor(look.ink));
    painter.drawText(box, Qt::AlignCenter, label);
}

// Buttons in the middle of a piece of the screen, the way a click finds them.
QImage buttons(const QStringList &labels, int pixels, const Look &look, const QString &family = {}, QSize size = {320, 90}) {
    QImage picture(size, QImage::Format_RGB32);
    picture.fill(QColor(look.page));
    QPainter painter(&picture);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setFont(font(pixels, family));
    const QFontMetrics metrics(painter.font());
    int width = 12 * (labels.size() - 1);
    for (const QString &label : labels)
        width += metrics.horizontalAdvance(label) + 28;
    int x = (size.width() - width) / 2;
    for (const QString &label : labels) {
        const QRect box(x, (size.height() - pixels - 14) / 2, metrics.horizontalAdvance(label) + 28, pixels + 14);
        drawButton(painter, box, label, look);
        x = box.right() + 13;
    }
    return picture;
}

QString readNow(Reader &reader, const QImage &picture, int budget = 5000, qint64 *took = nullptr) {
    QString words;
    int answers = 0;
    QElapsedTimer timer;
    timer.start();
    reader.read(picture, [&](const QString &text) {
        words = text;
        ++answers;
    }, budget);
    if (!QTest::qWaitFor([&] { return answers > 0; }, budget + 2000))
        return "no answer";
    if (took)
        *took = timer.elapsed();
    return words;
}

QString plain(const QString &text) { return text.toLower().simplified(); }

// A program that stands in for tesseract.
QString pretend(const QTemporaryDir &dir, const QString &name, const QByteArray &script) {
    QFile file(dir.filePath(name));
    if (!file.open(QIODevice::WriteOnly))
        return {};
    file.write("#!/bin/sh\n" + script);
    file.close();
    file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return file.fileName();
}

} // namespace

class ReaderTests : public QObject {
    Q_OBJECT

private slots:
    void readsButtons() {
        Reader reader;
        if (!reader.available())
            QSKIP("tesseract isn't installed");
        const QStringList labels{"Send", "Delete", "Verwijderen", "Place order", "Move to Trash", "OK"};
        readNow(reader, buttons({"Send"}, 13, looks.first()));

        int total = 0, right = 0;
        QList<qint64> times;
        for (const Look &look : looks) {
            QStringList wrong;
            for (const int pixels : {11, 12, 13, 14, 16}) {
                for (const QString &label : labels) {
                    // Two of the labels each time: the rest would only add minutes.
                    if ((labels.indexOf(label) + pixels) % 3)
                        continue;
                    qint64 took = 0;
                    const QString words = readNow(reader, buttons({label}, pixels, look), 5000, &took);
                    times << took;
                    ++total;
                    if (plain(words).contains(plain(label)))
                        ++right;
                    else
                        wrong << QString("%1 px %2 → “%3”").arg(pixels).arg(label, words);
                }
            }
            if (!wrong.isEmpty())
                qInfo().noquote() << look.name << "misread:" << wrong.join(", ");
        }
        std::sort(times.begin(), times.end());
        qInfo("%d of %d read right; %lld ms in the middle, %lld ms for the slowest", right, total,
              qint64(times[times.size() / 2]), qint64(times.last()));
        QVERIFY(right * 100 >= total * 95);
        // Under 200 when the PC has nothing else to do. A test runs next to
        // others, so it only says something about being far off.
        QVERIFY(times[times.size() / 2] < 600);
    }

    void keepsButtonsApart() {
        Reader reader;
        if (!reader.available())
            QSKIP("tesseract isn't installed");
        const QStringList lines = readNow(reader, buttons({"Cancel", "Delete"}, 13, looks[1])).split('\n');
        QCOMPARE(lines, QStringList({"Cancel", "Delete"}));
    }

    void readsMoreThanOneLine() {
        Reader reader;
        if (!reader.available())
            QSKIP("tesseract isn't installed");
        QImage picture(320, 120, QImage::Format_RGB32);
        picture.fill(QColor("#fafafa"));
        QPainter painter(&picture);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setFont(font(13));
        painter.setPen(QColor("#202020"));
        painter.drawText(QRect(20, 14, 280, 20), Qt::AlignLeft | Qt::AlignVCenter, "Delete 14 files for good?");
        drawButton(painter, QRect(130, 70, 80, 28), "Cancel", looks[0]);
        drawButton(painter, QRect(222, 70, 80, 28), "Yes", looks[3]);
        painter.end();
        const QString words = plain(readNow(reader, picture));
        QVERIFY2(words.contains("delete 14 files for good"), qPrintable(words));
        QVERIFY2(words.contains("cancel") && words.contains("yes"), qPrintable(words));
    }

    void readsTightAndLargePictures() {
        Reader reader;
        if (!reader.available())
            QSKIP("tesseract isn't installed");
        // Cut right around the button, and at twice the size on a sharp screen.
        for (const QString &label : {QString("Delete"), QString("Place order")})
            for (const int look : {0, 2, 3}) {
                const int width = QFontMetrics(font(13)).horizontalAdvance(label) + 28;
                for (const int spare : {-1, 0, 2})
                    QCOMPARE(readNow(reader, buttons({label}, 13, looks[look], {}, {width + spare, 26 + qMax(0, spare)})), label);
            }
        for (const int pixels : {20, 24, 26, 32, 40})
            for (const int look : {0, 2, 5}) {
                const QString words = readNow(reader, buttons({"Delete all"}, pixels, looks[look], {}, {640, 180}));
                QVERIFY2(words.contains("Delete all"), qPrintable(QString("%1 px, %2: “%3”").arg(pixels).arg(looks[look].name, words)));
            }
    }

    void readsADialogOnEveryScale_data() {
        QTest::addColumn<qreal>("scale");
        for (const qreal scale : {1.0, 1.25, 1.5, 2.0})
            QTest::addRow("%g", scale) << scale;
    }
    void readsADialogOnEveryScale() {
        Reader reader;
        if (!reader.available())
            QSKIP("tesseract isn't installed");
        QFETCH(qreal, scale);
        for (const Look &look : {looks[0], looks[1]}) {
            QImage picture((QSizeF(1000, 400) * scale).toSize(), QImage::Format_RGB32);
            picture.setDevicePixelRatio(scale);
            picture.fill(QColor(look.page));
            QPainter painter(&picture);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setFont(font(13));
            painter.setPen(QColor(look.ink));
            painter.drawText(QPoint(300, 200), "Delete 14 files for good?");
            painter.drawText(QPoint(300, 224), "They can not be brought back.");
            drawButton(painter, QRect(372, 326, 80, 28), "Cancel", look);
            drawButton(painter, QRect(460, 326, 80, 28), "Yes", looks[3]);
            painter.end();
            QString words;
            // It has a second and a half, which is short on a PC with much to do.
            for (int time = 0; time < 5 && words.isEmpty(); ++time) {
                bool answered = false;
                reader.readDialog(picture, [&](const QString &text) {
                    words = plain(text);
                    answered = true;
                });
                QTRY_VERIFY(answered);
            }
            for (const char *part : {"delete 14 files for good", "they can not be brought back", "cancel", "yes"})
                QVERIFY2(words.contains(part), qPrintable(words));
        }
    }

    void theFarSideChangesNothing() {
        // Words that run out of the picture, across from a dark bar and across
        // from nothing. What there is to read is the same.
        QTemporaryDir dir;
        Reader reader(pretend(dir, "tesseract", "[ \"$1\" = --list-langs ] && exit\ncksum\n"));
        const auto letters = [&](const char *bar) {
            QImage picture(320, 90, QImage::Format_RGB32);
            picture.fill(QColor("#fafafa"));
            QPainter painter(&picture);
            painter.fillRect(0, 0, 60, 90, QColor(bar));
            for (int x = 290; x < 320; x += 9)
                painter.fillRect(x, 40, 5, 10, QColor("#202020"));
            painter.end();
            return readNow(reader, picture);
        };
        const QString words = letters("#202020");
        QVERIFY(!words.isEmpty());
        QCOMPARE(words, letters("#fafafa"));
    }

    void findsNothingWhereNothingIs() {
        Reader reader;
        QImage empty(320, 90, QImage::Format_RGB32);
        empty.fill(QColor("#1e1e2e"));
        QCOMPARE(readNow(reader, empty), QString());
        QCOMPARE(readNow(reader, QImage()), QString());
        QCOMPARE(readNow(reader, QImage(1, 1, QImage::Format_RGB32)), QString());
    }

    void answersOnceWhateverHappens() {
        QTemporaryDir dir;
        const QImage picture = buttons({"Send"}, 14, looks.first());
        Reader missing(dir.filePath("nothing"));
        QVERIFY(!missing.available());
        QCOMPARE(readNow(missing, picture), QString());

        Reader broken(pretend(dir, "broken", "exit 3\n"));
        QVERIFY(broken.available());
        QCOMPARE(readNow(broken, picture), QString());

        Reader failing(pretend(dir, "failing", "echo half; exit 1\n"));
        QCOMPARE(readNow(failing, picture), QString());

        // Too slow: the answer comes on time, and the program is stopped.
        Reader slow(pretend(dir, "slow", "[ \"$1\" = --list-langs ] && { echo Languages here:; echo eng; exit; }\n"
                                         "echo $$ > \"$0.pid\"; exec sleep 30\n"));
        int answers = 0;
        QElapsedTimer timer;
        timer.start();
        slow.read(picture, [&](const QString &text) {
            QVERIFY(text.isEmpty());
            ++answers;
        }, 300);
        QTRY_COMPARE_WITH_TIMEOUT(answers, 1, 3000);
        QVERIFY2(timer.elapsed() < 1500, qPrintable(QString::number(timer.elapsed())));
        QFile pid(dir.filePath("slow.pid"));
        QVERIFY(pid.open(QIODevice::ReadOnly));
        const QString process = "/proc/" + QString::fromLatin1(pid.readAll().trimmed());
        QTRY_VERIFY(!QFileInfo::exists(process));
        QTest::qWait(200);
        QCOMPARE(answers, 1);

        // Even when it hangs on the very first question.
        Reader stuck(pretend(dir, "stuck", "exec sleep 3\n"));
        QCOMPARE(readNow(stuck, picture, 200), QString());
    }

    void asksForLanguagesOnce() {
        QTemporaryDir dir;
        Reader reader(pretend(dir, "tesseract", "if [ \"$1\" = --list-langs ]; then echo asked >> \"$0.log\"\n"
                                                "printf 'List of available languages in \"/x\" (4):\\nafr\\neng\\nosd\\nscript/Latin\\n'; exit; fi\n"
                                                "cat > /dev/null; echo \"$OMP_THREAD_LIMIT $*\"\n"));
        const QImage picture = buttons({"Send"}, 14, looks.first());
        int answers = 0;
        QStringList words;
        for (int i = 0; i < 3; ++i) {
            reader.read(picture, [&](const QString &text) {
                words << text;
                ++answers;
            }, 3000);
        }
        QTRY_COMPARE_WITH_TIMEOUT(answers, 3, 5000);
        QCOMPARE(words.first(), QString("1 stdin stdout --psm 11 --oem 1 -l eng+afr"));
        QCOMPARE(readNow(reader, picture), words.first());
        QFile log(dir.filePath("tesseract.log"));
        QVERIFY(log.open(QIODevice::ReadOnly));
        QCOMPARE(log.readAll(), QByteArray("asked\n"));
    }

    void leavesNothingOnTheDisk() {
        // The picture goes through a pipe: the program gets no file name, and
        // what it reads is a whole picture.
        QTemporaryDir dir;
        Reader reader(pretend(dir, "tesseract", "[ \"$1\" = --list-langs ] && exit\nhead -c 2; exit\n"));
        QCOMPARE(readNow(reader, buttons({"Send"}, 14, looks.first())), QString("P5"));
        QCOMPARE(QDir(dir.path()).entryList(QDir::Files), QStringList{"tesseract"});
    }
};

QTEST_MAIN(ReaderTests)
#include "reader_tests.moc"
