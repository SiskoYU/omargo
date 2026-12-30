#include "reader.h"

#include <QFileInfo>
#include <QLocale>
#include <QPointer>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>

#include <algorithm>
#include <array>
#include <utility>

namespace {

// A connected patch of pixels.
struct Patch {
    QList<int> pixels;
    QRect box;

    void add(int x, int y, int at) {
        pixels << at;
        box = box.united(QRect(x, y, 1, 1));
    }
    // Too big for a letter, or a line around something, or under it.
    bool isNoLetter() const {
        const int w = box.width(), h = box.height();
        return w > 80 || h > 40 || (w >= 30 && h >= 18 && pixels.size() * 4 < qsizetype(w) * h) || (w > 24 && h <= 3)
            || (h > 18 && w <= 2);
    }
};

// Calls back with every patch of neighbouring pixels that belong together.
template <typename Belongs, typename Together, typename Found>
void forPatches(QSize size, bool diagonal, Belongs belongs, Together together, Found found) {
    const int width = size.width(), height = size.height();
    QList<bool> seen(width * height, false);
    QList<int> open;
    for (int start = 0; start < width * height; ++start) {
        if (seen[start] || !belongs(start))
            continue;
        Patch patch;
        seen[start] = true;
        open = {start};
        while (!open.isEmpty()) {
            const int at = open.takeLast(), x = at % width, y = at / width;
            patch.add(x, y, at);
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    if ((!dx && !dy) || (!diagonal && dx && dy) || x + dx < 0 || y + dy < 0 || x + dx >= width || y + dy >= height)
                        continue;
                    const int next = at + dy * width + dx;
                    if (seen[next] || !belongs(next) || !together(at, next))
                        continue;
                    seen[next] = true;
                    open << next;
                }
            }
        }
        found(patch);
    }
}

// A picture of nothing but letters, and where in the original that is.
struct Letters {
    QImage image;
    QPointF corner;
    double scale = 1; // So many pixels of image for one of the original.

    QRectF inOriginal(const QRectF &box) const { return {corner + box.topLeft() / scale, box.size() / scale}; }

    // Tesseract now and then draws the box of a word some pixels too large, and then the
    // button beside it seems to touch it. Only a side that is really off is moved: with
    // a hair less of every box the words of one button would seem to be on two.
    QRect trimmed(const QRect &box) const {
        QRect inked;
        const QRect in = box & image.rect();
        for (int y = in.top(); y <= in.bottom(); ++y)
            for (int x = in.left(); x <= in.right(); ++x)
                if (image.constScanLine(y)[x] < 200)
                    inked |= QRect(x, y, 1, 1);
        if (inked.isNull())
            return box;
        const auto side = [this](int was, int is) { return qAbs(is - was) > 1.25 * scale ? is : was; };
        return QRect(QPoint(side(box.left(), inked.left()), side(box.top(), inked.top())), QPoint(side(box.right(), inked.right()), side(box.bottom(), inked.bottom())));
    }
};

// Dark letters on white, whatever the colours were: white on a blue button on a
// light page, grey on black. Tesseract was made for paper, and finds barely
// half of the buttons without this. Null when there is nothing like a letter.
Letters lettersOf(const QImage &picture) {
    const QImage grey = picture.convertToFormat(QImage::Format_Grayscale8);
    const int width = grey.width(), height = grey.height(), count = width * height;
    QList<int> level(count);
    for (int y = 0; y < height; ++y)
        std::copy_n(grey.constScanLine(y), width, level.begin() + y * width);

    // The page, the button and the lines around it are what the letters are on.
    QList<bool> ground(count, false);
    QList<int> patchOf(count, 0);
    int patches = 0;
    // A large letter covers as much as a small button, but never seven by seven.
    const auto isWide = [&](int at) {
        const int x = at % width, y = at / width;
        if (x < 3 || y < 3 || x + 3 >= width || y + 3 >= height)
            return false;
        for (const int next : {-3, 3, -3 * width, 3 * width, -3 - 3 * width, 3 - 3 * width, -3 + 3 * width, 3 + 3 * width})
            if (patchOf[at + next] != patchOf[at])
                return false;
        return true;
    };
    forPatches(grey.size(), false, [](int) { return true; }, [&](int a, int b) { return qAbs(level[a] - level[b]) <= 2; },
               [&](const Patch &patch) {
                   ++patches;
                   for (const int at : patch.pixels)
                       patchOf[at] = patches;
                   const bool large = patch.pixels.size() >= 300 && std::any_of(patch.pixels.begin(), patch.pixels.end(), isWide);
                   if (!large && !patch.isNoLetter())
                       return;
                   for (const int at : patch.pixels)
                       ground[at] = true;
               });

    // How far each other pixel is from the ground around it.
    constexpr int reach = 10;
    QList<int> ink(count, 0);
    for (int y = 0; y < height; ++y) {
        const int top = qMax(0, y - reach), bottom = qMin(height - 1, y + reach);
        std::array<int, 256> onGround{}, all{};
        int groundCount = 0, allCount = 0;
        const auto column = [&](int x, int change) {
            if (x < 0 || x >= width)
                return;
            for (int row = top; row <= bottom; ++row) {
                const int at = row * width + x;
                all[level[at]] += change;
                allCount += change;
                if (ground[at]) {
                    onGround[level[at]] += change;
                    groundCount += change;
                }
            }
        };
        for (int x = 0; x < reach; ++x)
            column(x, 1);
        for (int x = 0; x < width; ++x) {
            column(x + reach, 1);
            column(x - reach - 1, -1);
            const int at = y * width + x;
            if (ground[at])
                continue;
            const auto &levels = groundCount ? onGround : all;
            const int half = (groundCount ? groundCount : allCount) / 2;
            int middle = 0;
            for (int sum = levels[0]; sum <= half && middle < 255;)
                sum += levels[++middle];
            ink[at] = qAbs(level[at] - middle);
        }
    }

    // The pixels on the four sides of one. At the edge of the picture that is
    // the pixel itself: the next in line is at the far side, a row lower.
    const auto beside = [&](int at) {
        const int x = at % width;
        return std::array{x > 0 ? at - 1 : at, x + 1 < width ? at + 1 : at, at >= width ? at - width : at, at + width < count ? at + width : at};
    };

    // Letters stand on one ground. What lies between two is an edge.
    constexpr int faint = 24;
    QList<int> heights;
    QRect written;
    QList<bool> isLetter(count, false);
    forPatches(grey.size(), true, [&](int at) { return ink[at] >= faint; }, [](int, int) { return true; }, [&](const Patch &patch) {
        if (patch.isNoLetter())
            return;
        // What shows of the page around the rounded corners of a button that
        // fills the picture. It looks like an r, or a 4.
        const QRect &box = patch.box;
        if ((box.left() == 0 || box.right() == width - 1) && (box.top() == 0 || box.bottom() == height - 1))
            return;
        int low = 256, high = -1;
        for (const int at : patch.pixels) {
            for (const int next : beside(at)) {
                if (!ground[next])
                    continue;
                low = qMin(low, level[next]);
                high = qMax(high, level[next]);
            }
        }
        if (high - low > 16 && high >= 0)
            return;
        for (const int at : patch.pixels)
            isLetter[at] = true;
        written = written.united(patch.box);
        if (patch.box.height() >= 4)
            heights << patch.box.height();
    });
    if (heights.isEmpty())
        return {};
    std::nth_element(heights.begin(), heights.begin() + heights.size() / 2, heights.end());
    const int usual = heights[heights.size() / 2];
    // On a sharp screen everything is twice the size, the lines around a button
    // as well, and then a line looks like an l. Back to the ordinary size first.
    if (usual > 13) {
        const double smaller = 10.0 / usual;
        Letters found = lettersOf(grey.scaled(grey.size() * smaller, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
        found.corner /= smaller;
        found.scale *= smaller;
        return found;
    }

    // Full black for the strongest pixel around, so faint text counts as well.
    QList<int> across(count, 0);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            for (int near = qMax(0, x - 10); near <= qMin(width - 1, x + 10); ++near)
                if (isLetter[y * width + near])
                    across[y * width + x] = qMax(across[y * width + x], ink[y * width + near]);
    constexpr int margin = 8;
    QImage letters(width + 2 * margin, height + 2 * margin, QImage::Format_Grayscale8);
    letters.fill(Qt::white);
    for (int y = 0; y < height; ++y) {
        uchar *line = letters.scanLine(y + margin) + margin;
        for (int x = 0; x < width; ++x) {
            int strongest = faint;
            for (int near = qMax(0, y - 6); near <= qMin(height - 1, y + 6); ++near)
                strongest = qMax(strongest, across[near * width + x]);
            // The soft edge of a letter is part of it.
            const int at = y * width + x;
            bool near = isLetter[at];
            for (const int next : beside(at))
                near |= isLetter[next];
            if (near && !ground[at])
                line[x] = uchar(255 - qMin(255, ink[at] * 255 / strongest));
        }
    }

    // Letters of about twenty pixels are what tesseract reads best.
    letters = letters.copy(written.translated(margin, margin).adjusted(-margin, -margin, margin, margin));
    const double scale = qBound(1.0, 22.0 / usual, 3.0);
    return {letters.scaled(letters.size() * scale, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8),
            written.topLeft() - QPoint(margin, margin), scale};
}

// The plainest file there is: no compression, no metadata, nothing to parse.
QByteArray toPgm(const QImage &image) {
    QByteArray bytes = "P5\n" + QByteArray::number(image.width()) + ' ' + QByteArray::number(image.height()) + "\n255\n";
    for (int y = 0; y < image.height(); ++y)
        bytes.append(reinterpret_cast<const char *>(image.constScanLine(y)), image.width());
    return bytes;
}

// What to read with: the user's own language and English, when installed, or
// else whatever there is. Each one more makes it slower and less sure.
QString languagesFrom(const QString &listing) {
    QStringList installed;
    for (const QString &line : listing.split('\n')) {
        const QString name = line.trimmed();
        // The first line is a heading, "osd" and "equ" aren't languages.
        if (!name.isEmpty() && !name.contains(' ') && !name.contains('/') && name != "osd" && name != "equ")
            installed << name;
    }
    QStringList wanted;
    const auto want = [&](const QString &name) {
        if (installed.contains(name) && !wanted.contains(name))
            wanted << name;
    };
    for (const QString &tag : QLocale().uiLanguages()) {
        const QLocale locale(tag);
        if (locale.language() == QLocale::Chinese)
            want(locale.script() == QLocale::TraditionalChineseScript ? "chi_tra" : "chi_sim");
        want(QLocale::languageToCode(locale.language(), QLocale::ISO639Part2T));
    }
    want("eng");
    for (const QString &name : std::as_const(installed))
        if (wanted.size() < 2)
            want(name);
    return wanted.mid(0, 3).join('+');
}

bool isWord(const QString &text) {
    return std::any_of(text.begin(), text.end(), [](QChar c) { return c.isLetterOrNumber(); });
}

// Without empty lines, and without what a stray line or icon was taken for.
QString tidied(const QString &text) {
    QStringList lines;
    for (const QString &line : text.split('\n')) {
        QStringList words;
        for (const QString &word : line.split(' ', Qt::SkipEmptyParts))
            if (isWord(word))
                words << word;
        if (!words.isEmpty())
            lines << words.join(' ');
    }
    return lines.join('\n');
}

// ---- What is written where ----

struct Word {
    QString text;
    QRectF box;
    QString line; // Which one tesseract has it in.
    double sureness = 0; // Up to 100, as tesseract has it.

    // In Chinese and the like a sign says as much as some letters do.
    int letters() const {
        int count = 0;
        for (const QChar c : text)
            count += c.isLetterOrNumber() ? c.unicode() >= 0x2E80 ? 2 : 1 : 0;
        return count;
    }

    // How large the letters are, by what sticks out above and below in this word:
    // "no" is half as high as "Copy" in the same letters.
    double size() const {
        const auto has = [this](auto what) { return std::any_of(text.begin(), text.end(), what); };
        const double above = has([](QChar c) { return !c.isLower() || QStringLiteral("bdfhijklt").contains(c); }) ? 0.73 : 0.53;
        return box.height() / (above + (hangs() ? 0.21 : 0));
    }
    // Where the letters stand on.
    double foot() const { return box.bottom() - (hangs() ? 0.21 * size() : 0); }
    double awayFrom(const QPointF &point) const {
        return qMax(0.0, qMax(box.left() - point.x(), point.x() - box.right())) + qMax(0.0, qMax(box.top() - point.y(), point.y() - box.bottom()));
    }

private:
    bool hangs() const { return std::any_of(text.begin(), text.end(), [](QChar c) { return QStringLiteral("gjpqy").contains(c); }); }
};

// Tesseract's table: a line for each thing it found, and 5 is a word.
QList<Word> wordsIn(const QString &table, const Letters &letters) {
    QList<Word> words;
    for (const QString &row : table.split('\n')) {
        const QStringList cells = row.split('\t');
        if (cells.size() < 12 || cells[0] != "5" || !isWord(cells[11]))
            continue;
        const QRect box(cells[6].toInt(), cells[7].toInt(), cells[8].toInt(), cells[9].toInt());
        if (box.isValid())
            words << Word{cells[11].trimmed(), letters.inOriginal(letters.trimmed(box)), cells.mid(1, 4).join('.'), cells[10].toDouble()};
    }
    return words;
}

QString allOf(const QList<Word> &words) {
    QString text;
    for (qsizetype i = 0; i < words.size(); ++i)
        text += (i == 0 ? QString() : words[i].line == words[i - 1].line ? QStringLiteral(" ") : QStringLiteral("\n")) + words[i].text;
    return text;
}

// Whether they are written on the same thing: next to each other with no more
// than a space between them, also in letters that are all as wide as each other,
// or under each other as lines of one text are. Buttons next to each other, and
// the lines of a menu, are further apart.
bool belongTogether(const Word &one, const Word &other) {
    const double size = qMin(one.size(), other.size());
    const double across = qMax(one.box.left(), other.box.left()) - qMin(one.box.right(), other.box.right());
    const double shared = qMin(one.box.bottom(), other.box.bottom()) - qMax(one.box.top(), other.box.top());
    if (shared * 2 >= qMin(one.box.height(), other.box.height())) {
        // A comma is at the left of its place, and no button is called something with one at the end.
        const QString &left = one.box.left() < other.box.left() ? one.text : other.text;
        return across <= (left.endsWith(',') ? 1.15 : 0.9) * size;
    }
    return -across * 2 >= qMin(one.box.width(), other.box.width()) && qAbs(one.foot() - other.foot()) <= 1.55 * size
        && qMax(one.size(), other.size()) <= 1.4 * size;
}

// The words on one thing, a name of more than one line included.
QList<QList<Word>> togetherIn(const QList<Word> &words) {
    QList<QList<Word>> groups;
    QList<bool> taken(words.size(), false);
    for (qsizetype first = 0; first < words.size(); ++first) {
        if (std::exchange(taken[first], true))
            continue;
        QList<Word> group;
        QList<qsizetype> open{first};
        while (!open.isEmpty()) {
            const Word &word = words[open.takeLast()];
            group << word;
            for (qsizetype i = 0; i < words.size(); ++i)
                if (!taken[i] && belongTogether(word, words[i])) {
                    taken[i] = true;
                    open << i;
                }
        }
        // As somebody reads it: the lines from above, each from the left.
        std::sort(group.begin(), group.end(), [](const Word &a, const Word &b) { return a.foot() < b.foot(); });
        for (auto from = group.begin(), to = from; from != group.end(); from = to) {
            to = std::find_if(from, group.end(), [from](const Word &word) { return word.foot() - from->foot() > from->size() / 2; });
            std::sort(from, to, [](const Word &a, const Word &b) { return a.box.left() < b.box.left(); });
        }
        groups << group;
    }
    return groups;
}

QString inOneLine(const QList<Word> &words) {
    QStringList all;
    for (const Word &word : words)
        all << word.text;
    return all.join(' ');
}

// The words on the thing at this point, or nearest to it.
Reader::Found foundAt(const QList<Word> &words, const QPointF &point) {
    Reader::Found found;
    found.around = allOf(words);
    // How large the words are here. An icon is read as one or two letters, of
    // another size than those, and mostly it says that it isn't sure of them.
    QList<double> sizes;
    for (const int letters : {3, 2})
        for (const Word &word : words)
            if (sizes.isEmpty() || letters == 3)
                if (word.letters() >= letters && word.sureness >= 50)
                    sizes << word.size();
    if (sizes.isEmpty())
        return found;
    std::nth_element(sizes.begin(), sizes.begin() + sizes.size() / 2, sizes.end());
    const double usual = sizes[sizes.size() / 2];
    const auto isAlike = [usual](const Word &word) { return qMax(word.size(), usual) <= 1.4 * qMin(word.size(), usual); };
    const auto isName = [&](const Word &word) {
        return word.letters() >= 3 ? word.sureness >= (isAlike(word) ? 25 : 50) : word.letters() == 2 && isAlike(word) && word.sureness >= 80;
    };
    // The "3" of "Delete 3 files" as well, but not the bin beside it that was read as "TJ".
    const auto isClear = [&](const Word &word) {
        return word.sureness >= 80 && isAlike(word) && (word.letters() >= 3 || qMax(word.size(), usual) <= 1.15 * qMin(word.size(), usual));
    };

    struct Thing {
        QList<Word> words;
        QRectF name; // Null when there may only be an icon in it.
        double away = -1, nameAway = -1;
        bool level = false; // On the same line as the point.
    };
    QList<Thing> things;
    double nearest = -1, nearestName = -1;
    for (const QList<Word> &group : togetherIn(words)) {
        Thing thing{group, {}};
        for (const Word &word : group) {
            const double away = word.awayFrom(point);
            if (thing.away < 0 || away < thing.away)
                thing.away = away;
            if (!isName(word))
                continue;
            if (thing.nameAway < 0 || away < thing.nameAway)
                thing.nameAway = away;
            thing.name |= word.box;
            thing.level |= qAbs(word.foot() - 0.36 * word.size() - point.y()) <= 0.7 * word.size();
        }
        if (nearest < 0 || thing.away < nearest)
            nearest = thing.away;
        if (thing.nameAway >= 0 && (nearestName < 0 || thing.nameAway < nearestName))
            nearestName = thing.nameAway;
        things << thing;
    }
    // The name of an icon is no further from the middle of it.
    found.close = nearestName >= 0 && nearestName <= 3.5 * usual;

    // Between two that are as near there is no telling which it is. And what may only
    // be an icon counts, but it doesn't take the place of a name.
    const auto isNear = [&](const Thing &thing) { return thing.away <= nearest || (thing.nameAway >= 0 && thing.nameAway <= nearestName + usual / 8); };
    // The name under an icon has its middle under the point. When that isn't so, or when
    // names stand right under each other, this may be a menu, pressed beside a short name
    // with a longer one above or below it. Then the one on the same line counts as well.
    const auto countsToo = [&](const Thing &level) {
        return std::none_of(things.begin(), things.end(), [&](const Thing &thing) {
            return thing.nameAway >= 0 && isNear(thing) && !(thing.name.left() < level.name.right() && level.name.left() < thing.name.right())
                && qAbs(thing.name.center().x() - point.x()) <= usual;
        });
    };
    // The name of an icon is under it, and a row of tabs over it may be just as near. In
    // a menu, where the names begin at the same place, the line below is another choice.
    const Thing *below = nullptr;
    const bool onName = std::any_of(words.begin(), words.end(), [&](const Word &word) { return word.letters() >= 3 && isName(word) && word.awayFrom(point) <= 0; });
    if (!onName)
        for (const Thing &thing : std::as_const(things))
            if (thing.nameAway >= 0 && thing.nameAway <= 4.5 * usual && thing.name.top() > point.y() && thing.name.left() - usual <= point.x() && thing.name.right() + usual >= point.x()
                && std::none_of(things.begin(), things.end(), [&](const Thing &other) { return other.level && other.name.right() < point.x() && qAbs(other.name.left() - thing.name.left()) <= usual; })
                && (!below || thing.nameAway < below->nameAway))
                below = &thing;
    const Thing *beside = nullptr;
    for (const Thing &thing : std::as_const(things))
        if (thing.level && (!beside || thing.nameAway < beside->nameAway))
            beside = &thing;
    if (beside && !countsToo(*beside))
        beside = nullptr;

    QStringList texts, clear;
    for (const Thing &thing : std::as_const(things)) {
        if (!isNear(thing) && &thing != beside && &thing != below)
            continue;
        texts << inOneLine(thing.words);
        QList<Word> sure = thing.words;
        sure.removeIf([&](const Word &word) { return !isClear(word); });
        // Nor that bin when it is about as large as the letters: it doesn't stand on the
        // line of any of them. A comma can put one word a little lower, but not all.
        const QList<Word> names = sure;
        sure.removeIf([&](const Word &word) {
            double nearest = -1;
            for (const Word &name : names)
                if (const double lower = qAbs(word.foot() - name.foot()); name.letters() >= 3 && (nearest < 0 || lower < nearest))
                    nearest = lower;
            return word.letters() < 3 && nearest > 0.1 * usual && nearest < 0.5 * usual;
        });
        while (!sure.isEmpty() && sure.first().letters() < 2)
            sure.removeFirst();
        while (!sure.isEmpty() && sure.last().letters() < 2)
            sure.removeLast();
        if (!sure.isEmpty())
            clear << inOneLine(sure);
    }
    found.at = texts.join('\n');
    found.clear = clear.join('\n');
    return found;
}

} // namespace

Reader::Reader(const QString &program, QObject *parent)
    : QObject(parent), m_program(program.isEmpty() ? QStandardPaths::findExecutable("tesseract") : program) {}

bool Reader::available() const { return !m_program.isEmpty() && QFileInfo(m_program).isExecutable(); }

void Reader::askLanguages() {
    m_asked = true;
    auto *process = new QProcess(this);
    process->setStandardErrorFile(QProcess::nullDevice());
    connect(process, &QProcess::finished, this, [this, process] {
        languagesKnown(languagesFrom(QString::fromUtf8(process->readAllStandardOutput())));
        process->deleteLater();
    });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        languagesKnown({});
        process->deleteLater();
    });
    // Whatever goes wrong, reading goes on without the answer.
    QTimer::singleShot(5000, process, &QProcess::kill);
    process->start(m_program, {"--list-langs"});
}

void Reader::languagesKnown(const QString &languages) {
    m_languages = languages.isEmpty() ? "eng" : languages;
    for (const auto &start : std::exchange(m_waiting, {}))
        start();
}

void Reader::readDialog(const QImage &picture, std::function<void(const QString &)> done) {
    // On a sharp screen it is several times as much to go through, on the thread
    // that draws the panel, for the same words.
    const QSize usual = picture.deviceIndependentSize().toSize();
    read(usual.width() < picture.width() ? picture.scaled(usual, Qt::IgnoreAspectRatio, Qt::SmoothTransformation) : picture, std::move(done),
         3000, {2400, 1000}); // With a page full of text behind it, half of that is too short.
}

void Reader::read(const QImage &picture, std::function<void(const QString &)> done, int budget, const QSize &most) {
    // What matters is around the middle.
    QRect area(QPoint(), picture.size().boundedTo(most));
    area.moveCenter(picture.rect().center());
    const Letters letters = available() && !picture.isNull() ? lettersOf(picture.copy(area)) : Letters();
    recognise(letters.image, {}, budget, [done = std::move(done)](const QString &text) { done(tidied(text)); });
}

void Reader::readAt(const QImage &picture, const QPoint &point, std::function<void(const Found &)> done, int budget) {
    // Where the click lands is in it, also when it is at the edge of the picture.
    constexpr QSize most(800, 300);
    QRect area(QPoint(), picture.size().boundedTo(most));
    area.moveCenter(point);
    area.moveLeft(qBound(0, area.left(), picture.width() - area.width()));
    area.moveTop(qBound(0, area.top(), picture.height() - area.height()));
    const Letters letters = available() && !picture.isNull() ? lettersOf(picture.copy(area)) : Letters();
    recognise(letters.image, {"-c", "tessedit_create_tsv=1"}, budget,
              [letters, at = point - area.topLeft(), done = std::move(done)](const QString &table) { done(foundAt(wordsIn(table, letters), at)); });
}

// Letters is a picture of nothing else, or a null one when there are none.
void Reader::recognise(const QImage &letters, const QStringList &also, int budget, std::function<void(const QString &)> done) {
    // One answer, whichever comes first: the words, a failure or the clock.
    auto *timer = new QTimer(this);
    timer->setSingleShot(true);
    const QPointer<QTimer> clock = timer;
    const auto answer = [clock, done = std::move(done)](const QString &text) {
        if (!clock)
            return;
        delete clock.data();
        done(text);
    };
    connect(timer, &QTimer::timeout, this, [answer] { answer({}); }, Qt::QueuedConnection);
    timer->start(letters.isNull() ? 0 : budget);
    if (letters.isNull())
        return;

    const auto start = [this, clock, answer, also, bytes = toPgm(letters)] {
        if (!clock)
            return;
        auto *process = new QProcess(this);
        connect(clock, &QObject::destroyed, process, &QProcess::kill);
        connect(process, &QProcess::finished, this, [answer, process](int code, QProcess::ExitStatus status) {
            const bool fine = status == QProcess::NormalExit && code == 0;
            process->deleteLater();
            answer(fine ? QString::fromUtf8(process->readAllStandardOutput()) : QString());
        });
        connect(process, &QProcess::errorOccurred, this, [answer, process](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart)
                return;
            process->deleteLater();
            answer({});
        });
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        // More threads take longer to start than a button takes to read.
        environment.insert("OMP_THREAD_LIMIT", "1");
        process->setProcessEnvironment(environment);
        process->setStandardErrorFile(QProcess::nullDevice());
        // Sparse text: a button is no paragraph, and two buttons next to each
        // other are no sentence.
        process->start(m_program, QStringList{"stdin", "stdout", "--psm", "11", "--oem", "1", "-l", m_languages} + also);
        // Through a pipe, because what is on the screen stays off the disk.
        process->write(bytes);
        process->closeWriteChannel();
    };
    if (!m_languages.isEmpty())
        return start();
    m_waiting << start;
    if (!m_asked)
        askLanguages();
}
