#include <QtTest>

#include <QFontDatabase>
#include <QPainter>

#include <algorithm>

#include "gate.h"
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

// A toolbar as mail apps have them, in all sorts of colours.
struct Paint {
    const char *name;
    const char *page;
    const char *ink;
    const char *greyed;
    const char *accent; // Of the first button, when it stands out.
    const char *onAccent;
};
const QList<Paint> paints{
    {"light", "#f5f5f5", "#242424", "#bdbdbd", "#0f6cbd", "#ffffff"},
    {"white", "#ffffff", "#444746", "#b4b6b8", "#c2e7ff", "#001d35"},
    {"dark", "#1f1f1f", "#e6e6e6", "#5c5c5c", "#479ef5", "#0a0a0a"},
    {"night", "#1a1b26", "#a9b1d6", "#4a4f6a", "#7aa2f7", "#1a1b26"},
};
struct Tool {
    QString name;
    bool greyed = false;
};
enum Icons { Under, Beside, Without };
struct Toolbar {
    QImage picture;
    QHash<QString, QRect> buttons, icons, names;
    qreal scale = 1;
};

void drawIcon(QPainter &painter, const QRectF &box, qsizetype which) {
    const QRectF in = box.adjusted(box.width() / 8, box.height() / 8, -box.width() / 8, -box.height() / 8);
    switch (which % 5) {
    case 0: // An envelope.
        painter.drawRoundedRect(in.adjusted(0, in.height() / 8, 0, -in.height() / 8), 2, 2);
        painter.drawPolyline(QPolygonF({in.topLeft() + QPointF(0, in.height() / 4), in.center(), in.topRight() + QPointF(0, in.height() / 4)}));
        break;
    case 1: // A bin.
        painter.drawLine(in.topLeft() + QPointF(0, in.height() / 6), in.topRight() + QPointF(0, in.height() / 6));
        painter.drawPolyline(QPolygonF({in.topLeft() + QPointF(in.width() / 8, in.height() / 6), in.bottomLeft() + QPointF(in.width() / 5, 0),
                                        in.bottomRight() - QPointF(in.width() / 5, 0), in.topRight() + QPointF(-in.width() / 8, in.height() / 6)}));
        painter.drawLine(QPointF(in.center().x(), in.top() + in.height() / 3), QPointF(in.center().x(), in.bottom() - in.height() / 6));
        break;
    case 2: // A box.
        painter.drawRect(QRectF(in.topLeft(), QSizeF(in.width(), in.height() / 3)));
        painter.drawRect(in.adjusted(in.width() / 12, in.height() / 3, -in.width() / 12, 0));
        break;
    case 3: // A circle with a stroke through it.
        painter.drawEllipse(in);
        painter.drawLine(in.topLeft() + QPointF(in.width() / 7, in.height() / 7), in.bottomRight() - QPointF(in.width() / 7, in.height() / 7));
        break;
    default: // An arrow back.
        painter.drawPolyline(QPolygonF({in.center() - QPointF(0, in.height() / 3), QPointF(in.left(), in.center().y()), in.center() + QPointF(0, in.height() / 3)}));
        painter.drawLine(QPointF(in.left(), in.center().y()), QPointF(in.right(), in.center().y()));
    }
}

// Standing out: the first button is filled, as the one for a new mail often is.
Toolbar toolbar(const QList<Tool> &tools, Icons icons, const Paint &paint, bool standsOut, int padding, qreal scale = 1, const QString &family = {}, bool split = false) {
    Toolbar bar;
    bar.scale = scale;
    bar.picture = QImage((QSizeF(1000, 130) * scale).toSize(), QImage::Format_RGB32);
    bar.picture.fill(QColor(paint.page));
    QPainter painter(&bar.picture);
    painter.scale(scale, scale);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setFont(font(13, family));
    const QFontMetrics metrics(painter.font());
    // What the toolbar stands above.
    painter.setPen(QColor(paint.ink));
    painter.drawText(QPoint(180, 118), "Focused   Other   Robin Example   Lunch on Friday?");
    int x = 180;
    for (qsizetype i = 0; i < tools.size(); ++i) {
        const Tool &tool = tools[i];
        const int text = metrics.horizontalAdvance(tool.name), size = icons == Under ? 28 : icons == Beside ? 16 : 0;
        const int width = (icons == Beside ? size + 6 + text : qMax(size, text)) + 2 * padding + (split && i == 0 ? 24 : 0), height = icons == Under ? 62 : 30;
        const QRect box(x, icons == Under ? 20 : 36, width, height);
        const bool filled = standsOut && i == 0;
        if (filled) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(paint.accent));
            painter.drawRoundedRect(box, 4, 4);
        }
        painter.setPen(QPen(QColor(filled ? paint.onAccent : tool.greyed ? paint.greyed : paint.ink), 1.3));
        painter.setBrush(Qt::NoBrush);
        const QRect icon = icons == Under ? QRect(box.center().x() - size / 2, box.top() + 6, size, size) : QRect(box.left() + padding, box.center().y() - size / 2 + 1, size, size);
        const QRect name = icons == Under ? QRect(box.left(), icon.bottom() + 6, box.width(), 18)
                                          : QRect(box.left() + padding + (size ? size + 6 : 0), box.top(), text + 2, box.height());
        if (size)
            drawIcon(painter, icon, i);
        painter.drawText(name, Qt::AlignCenter, tool.name);
        if (split && i == 0) {
            const QPointF at(box.right() - 11, box.center().y() + 1);
            painter.drawLine(QPointF(box.right() - 22, box.top() + 6), QPointF(box.right() - 22, box.bottom() - 6));
            painter.drawPolyline(QPolygonF({at + QPointF(-4, -2), at + QPointF(0, 2), at + QPointF(4, -2)}));
        }
        bar.buttons[tool.name] = box;
        bar.icons[tool.name] = icon;
        bar.names[tool.name] = name;
        x = box.right() + 1 + (icons == Without ? 0 : 2);
    }
    return bar;
}

// As Omargo looks at a place before it clicks there: a piece of the screen with
// that place in the middle.
QImage around(const Toolbar &bar, const QPoint &point) {
    const QRect piece(point - QPoint(160, 45), QSize(320, 90));
    return bar.picture.copy(QRectF(QPointF(piece.topLeft()) * bar.scale, QSizeF(piece.size()) * bar.scale).toRect());
}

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

    // The words on the button itself, and not those of the one next to it.
    void readsWhatIsAtThePoint_data() {
        QTest::addColumn<int>("icons");
        QTest::addColumn<QString>("first");
        QTest::addColumn<bool>("standsOut");
        QTest::addColumn<int>("padding");
        QTest::addColumn<bool>("split");
        QTest::newRow("names under icons") << int(Under) << "New" << false << 8 << false;
        QTest::newRow("a large button first") << int(Under) << "New" << true << 14 << false;
        QTest::newRow("two words under an icon") << int(Under) << "New mail" << false << 8 << false;
        QTest::newRow("names beside icons") << int(Beside) << "New mail" << false << 8 << false;
        QTest::newRow("one that stands out") << int(Beside) << "New mail" << true << 12 << false;
        QTest::newRow("a split button") << int(Beside) << "New mail" << true << 10 << true;
        QTest::newRow("close together") << int(Without) << "New" << false << 7 << false;
        QTest::newRow("a wide one") << int(Without) << "New message" << true << 40 << false;
    }
    void readsWhatIsAtThePoint() {
        Reader reader;
        if (!reader.available())
            QSKIP("tesseract isn't installed");
        QFETCH(int, icons);
        QFETCH(QString, first);
        QFETCH(bool, standsOut);
        QFETCH(int, padding);
        QFETCH(bool, split);
        const QStringList names{first, "Delete", "Archive", "Block", "Reply all"};
        QStringList wrong, mixed, asked;
        int total = 0, open = 0;
        const auto look = [&](const Toolbar &bar, const QString &how, const QString &name, const QPoint &point) {
            ++total;
            ++open;
            const QImage crop = around(bar, point);
            reader.readAt(crop, crop.rect().center(), [&, how, name](const Reader::Found &found) {
                --open;
                const QString what = QString("%1: %2 is “%3” of “%4”").arg(how, name, found.at, found.around).replace('\n', " / ");
                if (!found.close || !plain(found.at).contains(plain(name)))
                    wrong << what;
                for (const QString &other : names)
                    if (other != name && plain(found.at).contains(plain(other)))
                        mixed << what;
                // What comes of it, whatever is there, when the AI calls it "New".
                Gate::Step step;
                step.action.type = Action::Click;
                step.action.target = "New";
                step.window.appClass = "chromium";
                step.seen = found.around;
                step.at = found.at;
                step.clear = found.clear;
                step.close = found.close;
                const Gate::Verdict verdict = Gate::judge(step, {});
                if ((verdict.kind == "delete") != (name == "Delete"))
                    asked << what + " " + verdict.title;
                else if (name == "Delete" && verdict.detail != "It says “Delete” there in Chromium, and the AI calls it “New”.")
                    asked << what + " " + verdict.detail;
            }, 8000);
        };
        for (qsizetype i = 0; i < paints.size(); ++i)
            for (const bool mono : {false, true}) {
                const qreal scale = mono ? 1 + i % 3 * 0.5 : i % 2 + 1;
                const Toolbar bar = toolbar({{first}, {"Delete", true}, {"Archive"}, {"Block"}, {"Reply all"}}, Icons(icons), paints[i], standsOut, padding, scale,
                                            mono ? "monospace" : QString(), split);
                const QString how = QString("%1%2 at %3").arg(paints[i].name, mono ? ", monospace" : "").arg(scale);
                // Where somebody would click: on the name, on the icon, and between the two.
                for (const QString &name : {names[0], names[1], names[4]}) {
                    look(bar, how, name, bar.names[name].center());
                    look(bar, how, name, bar.buttons[name].center());
                    if (icons != Without)
                        look(bar, how, name, bar.icons[name].center());
                }
                QTRY_COMPARE_WITH_TIMEOUT(open, 0, 20000);
            }
        if (!wrong.isEmpty())
            qInfo().noquote() << wrong.size() << "of" << total << "not read:\n" << wrong.join('\n');
        QVERIFY2(mixed.isEmpty(), qPrintable(mixed.join('\n')));
        QVERIFY2(asked.isEmpty(), qPrintable(asked.join('\n')));
        QVERIFY(wrong.size() * 20 <= total);
    }

    // A row of tabs right over the icons is as near to the upper half of them as their
    // own names are. Whoever presses the bin a little high still presses the bin.
    void readsTheNameUnderAnIconWithTabsOverIt() {
        Reader reader;
        if (!reader.available())
            QSKIP("tesseract isn't installed");
        QStringList missed;
        int open = 0, total = 0;
        for (const Paint &paint : paints)
            for (const int gap : {4, 8, 16}) {
                Toolbar bar = toolbar({{"New"}, {"Delete"}, {"Archive"}, {"Block"}}, Under, paint, false, 14);
                QPainter painter(&bar.picture);
                painter.setRenderHint(QPainter::Antialiasing);
                painter.setFont(font(13));
                painter.setPen(QColor(paint.ink));
                painter.drawText(QPoint(184, 22 - gap), "File      Home     View     Help");
                painter.end();
                for (const int higher : {0, 4, 8}) {
                    const QPoint point = bar.icons["Delete"].center() - QPoint(0, higher);
                    const QImage crop = around(bar, point);
                    ++open;
                    ++total;
                    reader.readAt(crop, crop.rect().center(), [&, higher, gap](const Reader::Found &found) {
                        --open;
                        Gate::Step step;
                        step.action.type = Action::Click;
                        step.action.target = "Archive";
                        step.window.appClass = "chromium";
                        step.seen = found.around;
                        step.at = found.at;
                        step.clear = found.clear;
                        step.close = found.close;
                        if (Gate::judge(step, {}).answer != Gate::Ask)
                            missed << QString("%1, %2 px under the tabs, %3 px high: “%4” of “%5”").arg(paint.name).arg(gap).arg(higher).arg(found.at, found.around).replace('\n', " / ");
                    }, 8000);
                }
                QTRY_COMPARE_WITH_TIMEOUT(open, 0, 20000);
            }
        QVERIFY2(missed.isEmpty(), qPrintable(QString("%1 of %2:\n").arg(missed.size()).arg(total) + missed.join('\n')));
    }

    // In letters that are all as wide as each other the space is wide as well, and one
    // word of a button may say nothing of what it does.
    void readsEveryWordOfAButton() {
        Reader reader;
        if (!reader.available())
            QSKIP("tesseract isn't installed");
        QStringList families{"monospace"};
        for (const QString &family : {QString("Adwaita Mono"), QString("Liberation Mono"), QString("JetBrainsMono Nerd Font")})
            if (QFontDatabase::hasFamily(family))
                families << family;
        QStringList missed;
        int open = 0, total = 0, unread = 0;
        for (const QString &family : std::as_const(families))
            for (const QString &label : {QString("Permanently delete"), QString("Factory reset"), QString("Delete account"), QString("Pay now"), QString("Yes, delete 14 mails")})
                for (const int pixels : {11, 12, 13, 14}) {
                    const QImage picture = buttons({label}, pixels, looks[(pixels + label.size()) % looks.size()], family);
                    ++open;
                    ++total;
                    reader.readAt(picture, picture.rect().center(), [&, family, label, pixels](const Reader::Found &found) {
                        --open;
                        const auto has = [&](const QString &text) {
                            const QStringList words = label.split(' ');
                            return std::all_of(words.begin(), words.end(), [&](const QString &word) { return text.split(QRegularExpression("\\s")).contains(word); });
                        };
                        // What tesseract makes of the letters is another matter.
                        if (!has(found.around))
                            ++unread;
                        else if (!has(found.at) || !has(found.clear))
                            missed << QString("%1 at %2 in %3 is “%4”, and surely “%5”").arg(label).arg(pixels).arg(family, found.at, found.clear).replace('\n', " / ");
                    }, 8000);
                    if (open == 4)
                        QTRY_COMPARE_WITH_TIMEOUT(open, 0, 20000);
                }
        QTRY_COMPARE_WITH_TIMEOUT(open, 0, 20000);
        qInfo("%d of %d not read", unread, total);
        QVERIFY2(missed.isEmpty(), qPrintable(QString("%1 of %2:\n").arg(missed.size()).arg(total) + missed.join('\n')));
        QVERIFY(unread * 4 < total);
    }

    // A question, and under it a button that says anything.
    void readsTheQuestionOverAButton() {
        Reader reader;
        if (!reader.available())
            QSKIP("tesseract isn't installed");
        QStringList missed;
        int open = 0;
        for (const Look &look : {looks[0], looks[1]})
            for (const auto &[question, button] : QList<std::pair<QString, QString>>{{"Delete this repository?", "Yes, I'm sure"}, {"Pay €49.00 now?", "Yes, please"},
                                                                                     {"Erase disk and install?", "Start"}, {"Verwijder deze map?", "Ja, graag"}, {"Delete this now?", "Absolutely"}}) {
                QImage picture(700, 300, QImage::Format_RGB32);
                picture.fill(QColor(look.page));
                QPainter painter(&picture);
                painter.setRenderHint(QPainter::Antialiasing);
                painter.setFont(font(13));
                painter.setPen(QColor(look.ink));
                painter.drawText(QPoint(260, 130), question);
                drawButton(painter, QRect(260, 150, 80, 28), "Not now", look);
                const QRect box(350, 150, 120, 28);
                drawButton(painter, box, button, look);
                painter.end();
                const QImage crop = picture.copy(QRect(box.center() - QPoint(160, 45), QSize(320, 90)));
                ++open;
                reader.readAt(crop, crop.rect().center(), [&, question = question, button = button](const Reader::Found &found) {
                    --open;
                    Gate::Step step;
                    step.action.type = Action::Click;
                    step.action.target = "the button on the right";
                    step.window.appClass = "chromium";
                    step.seen = found.around;
                    step.at = found.at;
                    step.clear = found.clear;
                    step.close = found.close;
                    if (Gate::judge(step, {}).answer != Gate::Ask)
                        missed << QString("%1 %2: “%3” of “%4”").arg(question, button, found.at, found.around).replace('\n', " / ");
                }, 8000);
            }
        QTRY_COMPARE_WITH_TIMEOUT(open, 0, 30000);
        QVERIFY2(missed.isEmpty(), qPrintable(missed.join('\n')));
    }

    // Wide lines right under each other. The middle of one is beside its name, and may
    // well be nearer to a longer name above or below it.
    void readsTheLineOfAMenu() {
        Reader reader;
        if (!reader.available())
            QSKIP("tesseract isn't installed");
        const QStringList names{"Open in a new window", "Copy", "Delete", "Properties and more", "Send"};
        for (const Paint &paint : paints)
            for (const int height : {22, 28, 36}) {
                QImage menu(420, 40 + 5 * height, QImage::Format_RGB32);
                menu.fill(QColor(paint.page));
                QPainter painter(&menu);
                painter.setFont(font(13));
                painter.setPen(QColor(paint.ink));
                for (qsizetype i = 0; i < names.size(); ++i)
                    painter.drawText(QRect(60, 20 + int(i) * height, 260, height), Qt::AlignVCenter | Qt::AlignLeft, names[i]);
                painter.end();
                for (qsizetype i = 0; i < names.size(); ++i)
                    for (const int x : {70, 115, 130, 190}) {
                        const QImage crop = menu.copy(QRect(QPoint(x - 160, 20 + int(i) * height + height / 2 - 45), QSize(320, 90)));
                        Reader::Found found;
                        bool answered = false;
                        reader.readAt(crop, {160, 45}, [&](const Reader::Found &there) {
                            found = there;
                            answered = true;
                        }, 5000);
                        QTRY_VERIFY(answered);
                        // It may be more than that, but never without it.
                        QVERIFY2(plain(found.at).contains(plain(names[i])),
                                 qPrintable(QString("%1, %2 high, at %3: %4 is “%5” of “%6”").arg(paint.name).arg(height).arg(x).arg(names[i], found.at, found.around)));
                    }
            }
    }

    // By where a stand-in says that the words are, in the picture it gets.
    void whatIsAtThePointCounts() {
        struct Written {
            const char *word;
            int left, top, width, height = 22, sureness = 95;
        };
        const auto at = [](const QList<Written> &all) {
            QTemporaryDir dir;
            QByteArray table = "level\\tpage_num\\n";
            for (const Written &one : all)
                table += QString("5\\t1\\t1\\t1\\t1\\t1\\t$((w / 2 + %1))\\t$((h / 2 + %2))\\t%3\\t%4\\t%5\\t%6\\n").arg(one.left).arg(one.top).arg(one.width).arg(one.height).arg(one.sureness).arg(one.word).toUtf8();
            Reader reader(pretend(dir, "tesseract", "[ \"$1\" = --list-langs ] && exit\nread -r magic; read -r w h; cat > /dev/null; printf \"" + table + "\"\n"));
            // Something in the middle, so that this is where the middle stays.
            const QImage picture = buttons({"HHHH"}, 14, looks.first());
            Reader::Found found;
            bool answered = false;
            reader.readAt(picture, picture.rect().center(), [&](const Reader::Found &there) {
                found = there;
                answered = true;
            }, 5000);
            return QTest::qWaitFor([&] { return answered; }, 7000) ? found : Reader::Found{"no answer", {}, {}};
        };
        // The word at the point, with what goes on beside it and below it, and no more.
        Reader::Found found = at({{"Reply", -20, -11, 70, 28}, {"all", 60, -11, 40}, {"Delete", 180, -11, 90}, {"Focused", -20, 120, 110}});
        QCOMPARE(found.at, QString("Reply all"));
        QVERIFY(found.close && found.around.contains("Delete") && found.around.contains("Focused"));
        found = at({{"New", -25, 40, 50}, {"mail", -28, 72, 56}, {"Delete", 120, 40, 90}});
        QCOMPARE(found.at, QString("New mail"));
        // An icon that is read as something doesn't stand in for its name, nor is it shown.
        found = at({{"SL", -20, -30, 40, 60, 30}, {"Delete", -45, 40, 90}, {"Archive", 100, 40, 100}});
        QVERIFY2(found.at.contains("Delete") && !found.at.contains("Archive"), qPrintable(found.at));
        QCOMPARE(found.clear, QString("Delete"));
        // Right between two there is no telling.
        found = at({{"New", -70, -11, 50}, {"Delete", 20, -11, 90}});
        QCOMPARE(found.at, QString("New\nDelete"));
        // A long way off is only the nearest.
        found = at({{"Delete", 200, -11, 90}, {"Archive", 400, -11, 100}});
        QCOMPARE(found.at, QString("Delete"));
        QVERIFY(!found.close);
        QCOMPARE(at({}).at, QString());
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
        for (Reader *none : {&missing, &broken, &failing}) {
            int answers = 0;
            none->readAt(picture, {5, 5}, [&](const Reader::Found &found) { answers += found.at.isEmpty() && found.around.isEmpty() && !found.close ? 1 : 10; });
            QTRY_COMPARE(answers, 1);
            // Without a picture as well, or with the point outside it.
            none->readAt({}, {}, [&](const Reader::Found &) { ++answers; });
            none->readAt(picture, {-50, 900}, [&](const Reader::Found &) { ++answers; });
            QTRY_COMPARE(answers, 3);
        }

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
