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

// Dark letters on white, whatever the colours were: white on a blue button on a
// light page, grey on black. Tesseract was made for paper, and finds barely
// half of the buttons without this. Null when there is nothing like a letter.
QImage lettersOf(const QImage &picture) {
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
    if (usual > 13)
        return lettersOf(grey.scaled(grey.size() * (10.0 / usual), Qt::IgnoreAspectRatio, Qt::SmoothTransformation));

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
    return letters.scaled(letters.size() * scale, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
        .convertToFormat(QImage::Format_Grayscale8);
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

// Without empty lines, and without what a stray line or icon was taken for.
QString tidied(const QString &text) {
    QStringList lines;
    for (const QString &line : text.split('\n')) {
        QStringList words;
        for (const QString &word : line.split(' ', Qt::SkipEmptyParts))
            if (std::any_of(word.begin(), word.end(), [](QChar c) { return c.isLetterOrNumber(); }))
                words << word;
        if (!words.isEmpty())
            lines << words.join(' ');
    }
    return lines.join('\n');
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
         1500, {2400, 1000});
}

void Reader::read(const QImage &picture, std::function<void(const QString &)> done, int budget, const QSize &most) {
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

    // What matters is around the middle, where the click lands.
    QRect area(QPoint(), picture.size().boundedTo(most));
    area.moveCenter(picture.rect().center());
    const QImage letters = available() && !picture.isNull() ? lettersOf(picture.copy(area)) : QImage();
    timer->start(letters.isNull() ? 0 : budget);
    if (letters.isNull())
        return;

    const auto start = [this, clock, answer, bytes = toPgm(letters)] {
        if (!clock)
            return;
        auto *process = new QProcess(this);
        connect(clock, &QObject::destroyed, process, &QProcess::kill);
        connect(process, &QProcess::finished, this, [answer, process](int code, QProcess::ExitStatus status) {
            const bool fine = status == QProcess::NormalExit && code == 0;
            process->deleteLater();
            answer(fine ? tidied(QString::fromUtf8(process->readAllStandardOutput())) : QString());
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
        process->start(m_program, {"stdin", "stdout", "--psm", "11", "--oem", "1", "-l", m_languages});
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
