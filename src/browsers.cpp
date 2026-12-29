#include "browsers.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>

namespace {

const QByteArray word = "--force-renderer-accessibility";

bool isWord(const QByteArray &line) { return line.trimmed() == word; }
// The user may have it among others on a line, or say how much is told with it.
bool isSaid(const QByteArray &line) {
    const QList<QByteArray> words = line.simplified().split(' ');
    return !words.first().startsWith('#') && std::any_of(words.cbegin(), words.cend(), [](const QByteArray &one) { return one == word || one.startsWith(word + '='); });
}

// What is in a file, or nothing with *readable false when there is one that can't be read.
QByteArray contents(const QString &path, bool *readable = nullptr) {
    QFile file(path);
    const bool opened = file.open(QIODevice::ReadOnly);
    if (readable)
        *readable = opened || !file.exists();
    return opened ? file.readAll() : QByteArray();
}

} // namespace

Browsers::Places Browsers::usual() {
    return {QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation), {"/usr/bin", "/usr/local/bin"}};
}

Browsers::Browsers(const Places &places, QObject *parent) : QObject(parent), m_places(places) { refresh(); }

QString Browsers::names() const {
    QStringList names;
    for (const Browser &browser : m_found)
        names << browser.name;
    return names.join(", ");
}

void Browsers::refresh() {
    struct Known {
        QString name, program, file;
    };
    static const QList<Known> known{{"Chromium", "chromium", "chromium-flags.conf"},
                                    {"Google Chrome", "google-chrome-stable", "chrome-flags.conf"},
                                    {"Brave", "brave", "brave-flags.conf"},
                                    {"Microsoft Edge", "microsoft-edge-stable", "microsoft-edge-stable-flags.conf"},
                                    {"Vivaldi", "vivaldi-stable", "vivaldi-stable.conf"}};
    constexpr qint64 largestLauncher = 4 << 20;
    m_found.clear();
    m_telling = true;
    for (const Known &browser : known) {
        // Not every package has a launcher that reads one.
        const bool reads = std::any_of(m_places.programs.cbegin(), m_places.programs.cend(), [&](const QString &directory) {
            const QString program = directory + '/' + browser.program;
            return QFileInfo(program).size() < largestLauncher && contents(program).contains(browser.file.toUtf8());
        });
        if (!reads)
            continue;
        m_found << Browser{browser.name, m_places.config + '/' + browser.file};
        const QList<QByteArray> lines = contents(m_found.last().file).split('\n');
        m_telling &= std::any_of(lines.cbegin(), lines.cend(), isSaid);
    }
    m_telling &= !m_found.isEmpty();
    emit changed();
}

void Browsers::set(bool telling) {
    QStringList problems;
    // Where it isn't known who put it in, as with an older Omargo, the user wants it
    // out of all of them.
    QList<QByteArray> ours = contents(added()).split('\n');
    ours.removeAll({});
    const bool known = !ours.isEmpty();
    for (const Browser &browser : std::as_const(m_found)) {
        bool readable = true;
        const QByteArray before = contents(browser.file, &readable);
        QList<QByteArray> lines = before.split('\n');
        const bool has = std::any_of(lines.cbegin(), lines.cend(), isSaid);
        if (readable && has == telling)
            continue;
        const bool theirs = known && !ours.contains(browser.name.toUtf8());
        if (readable && !telling && std::any_of(lines.cbegin(), lines.cend(), [theirs](const QByteArray &line) { return isSaid(line) && (theirs || !isWord(line)); }))
            problems << tr("%1 has it on a line of your own, so take it out there: %2").arg(browser.file, QString::fromLatin1(word));
        if (readable && !telling && theirs)
            continue;
        QByteArray after;
        if (telling) {
            after = before + (before.isEmpty() || before.endsWith('\n') ? "" : "\n") + word + '\n';
        } else {
            lines.erase(std::remove_if(lines.begin(), lines.end(), isWord), lines.end());
            after = lines.join('\n');
        }
        // All or nothing: the rest of the file is the user's.
        QSaveFile file(browser.file);
        file.setDirectWriteFallback(false);
        if (!readable || !file.open(QIODevice::WriteOnly) || file.write(after) != after.size() || !file.commit())
            problems << tr("%1 couldn't be changed: %2").arg(browser.file, readable ? file.errorString() : tr("it can't be read"));
        else if (telling)
            ours << browser.name.toUtf8();
        else
            ours.removeAll(browser.name.toUtf8());
    }
    if (ours.isEmpty()) {
        QFile::remove(added());
    } else {
        QDir().mkpath(QFileInfo(added()).absolutePath(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        QSaveFile list(added());
        if (!list.open(QIODevice::WriteOnly) || list.write(ours.join('\n') + '\n') < 0 || !list.commit())
            qWarning("omargo: %s", qPrintable(list.errorString()));
    }
    m_problem = problems.join(' ');
    refresh();
}
