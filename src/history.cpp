#include "history.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

namespace {

constexpr qint64 largest = 1024 * 1024;
constexpr int kept = 2000;
constexpr QFile::Permissions onlyMe = QFile::ReadOwner | QFile::WriteOwner;

// Reads a file's lines from the last to the first, a block at a time, so the
// newest few cost the same however long the file is.
class LinesFromTheEnd {
public:
    explicit LinesFromTheEnd(QFile &file) : m_file(file), m_position(file.size()) {}

    // Null when there are no more.
    QByteArray next() {
        qsizetype end = m_block.lastIndexOf('\n');
        while (end < 0 && m_position > 0) {
            const qint64 size = qMin<qint64>(m_position, 64 * 1024);
            m_position -= size;
            if (!m_file.seek(m_position))
                return {};
            const QByteArray earlier = m_file.read(size);
            end = earlier.lastIndexOf('\n');
            m_block.prepend(earlier);
        }
        const QByteArray line = m_block.mid(end + 1);
        m_block.truncate(qMax<qsizetype>(end, 0));
        return line.isNull() ? QByteArray("") : line;
    }
    bool atEnd() const { return m_position == 0 && m_block.isEmpty(); }

private:
    QFile &m_file;
    qint64 m_position;
    QByteArray m_block;
};

// Leaves the newest lines of a file that has grown too long.
void shorten(const QString &path) {
    QFile file(path);
    if (file.size() <= largest || !file.open(QIODevice::ReadOnly))
        return;
    LinesFromTheEnd lines(file);
    QByteArrayList newest;
    while (newest.size() < kept && !lines.atEnd())
        if (const QByteArray line = lines.next(); !line.isEmpty())
            newest.prepend(line + '\n');
    QSaveFile shorter(path);
    if (shorter.open(QIODevice::WriteOnly) && shorter.write(newest.join()) >= 0 && shorter.setPermissions(onlyMe))
        shorter.commit();
}

} // namespace

History::History(const QString &file, QObject *parent) : QObject(parent), m_file(file) {
    if (m_file.isEmpty()) {
        const QString folder = QStandardPaths::writableLocation(QStandardPaths::GenericStateLocation) + "/omargo";
        m_file = folder + "/history.jsonl";
        // Something else may have made it first, for anyone to look in.
        QFile::setPermissions(folder, onlyMe | QFile::ExeOwner);
    }
    shorten(m_file);
}

void History::add(const QString &kind, const QString &text, const QString &app, const QString &outcome) {
    if (!m_enabled)
        return;
    QJsonObject entry{{"time", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}, {"kind", kind}, {"text", text}};
    if (!app.isEmpty())
        entry["app"] = app;
    if (!outcome.isEmpty())
        entry["outcome"] = outcome;

    QDir().mkpath(QFileInfo(m_file).absolutePath(), onlyMe | QFile::ExeOwner);
    // Unbuffered, so a line is one write and never ends up half in the file. It
    // starts with a new line of its own when a full disk once cut one short.
    QFile file(m_file);
    if (!file.open(QIODevice::ReadWrite | QIODevice::Append | QIODevice::Unbuffered, onlyMe))
        return;
    QByteArray line = QJsonDocument(entry).toJson(QJsonDocument::Compact) + '\n';
    if (file.size() > 0 && file.seek(file.size() - 1) && file.read(1) != "\n")
        line.prepend('\n');
    if (file.write(line) == line.size())
        emit changed();
}

QVariantList History::recent(int count) const {
    QVariantList entries;
    QFile file(m_file);
    if (!file.open(QIODevice::ReadOnly))
        return entries;
    LinesFromTheEnd lines(file);
    while (entries.size() < count && !lines.atEnd()) {
        const QJsonObject entry = QJsonDocument::fromJson(lines.next()).object();
        const QDateTime time = QDateTime::fromString(entry.value("time").toString(), Qt::ISODateWithMs);
        const QString kind = entry.value("kind").toString();
        if (!time.isValid() || kind.isEmpty()) // Damaged, or not one of ours.
            continue;
        entries << QVariantMap{{"time", time.toLocalTime()}, {"kind", kind}, {"text", entry.value("text").toString()},
                               {"app", entry.value("app").toString()}, {"outcome", entry.value("outcome").toString()}};
    }
    return entries;
}

void History::clear() {
    // Emptied rather than removed: it stays a file only this user can read.
    if (QFile file(m_file); file.exists() && file.resize(0))
        emit changed();
}
