#include "autostart.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>

#include <utility>

#include "settings.h"

namespace {

// With its whole path: at login systemd looks for a program before ~/.local/bin is in
// the PATH, and leaves out what it can't find.
QByteArray contents(const QString &program) {
    QString path = program;
    static const QRegularExpression plain("^[\\w/.+-]+$");
    if (!plain.match(path).hasMatch()) {
        // Once for between the quotes, and once more for the file it is in.
        for (const char *special : {"\\", "\"", "`", "$"})
            path.replace(QLatin1String(special), QLatin1String("\\") + QLatin1String(special));
        path = '"' + path.replace("\\", "\\\\").replace("%", "%%") + '"';
    }
    return "[Desktop Entry]\nType=Application\nName=Omargo\nIcon=omargo\nExec=" + path.toUtf8() + " start --hidden\nNoDisplay=true\n";
}

QString installed() {
    const QString found = QStandardPaths::findExecutable("omargo");
    return found.isEmpty() ? QCoreApplication::applicationFilePath() : found;
}

}

Autostart::Autostart(const QString &directory, const QString &program)
    : m_file((directory.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/autostart" : directory)
             + "/omargo.desktop"), m_contents(contents(program.isEmpty() ? installed() : program)) {}

bool Autostart::enabled() const {
    // Other programs that list what starts at login switch it off in the file.
    static const QRegularExpression hidden("^Hidden\\s*=\\s*true\\s*$", QRegularExpression::MultilineOption);
    QFile file(m_file);
    return file.open(QIODevice::ReadOnly) && !hidden.match(QString::fromUtf8(file.readAll())).hasMatch();
}

bool Autostart::set(bool enabled, QString *error) const {
    if (enabled == this->enabled())
        return true;
    if (!enabled) {
        QFile file(m_file);
        const bool gone = file.remove();
        if (!gone && error)
            *error = file.errorString();
        return gone;
    }
    return write(error);
}

bool Autostart::write(QString *error) const {
    QDir().mkpath(QFileInfo(m_file).absolutePath());
    QSaveFile file(m_file);
    file.setDirectWriteFallback(false);
    const bool written = file.open(QIODevice::WriteOnly) && file.write(m_contents) > 0 && file.commit();
    if (!written && error)
        *error = file.errorString();
    return written;
}

void Autostart::correct() const {
    static const QRegularExpression ours("\\A\\[Desktop Entry\\]\nType=Application\nName=Omargo\nIcon=omargo\nExec=.*omargo\"? start --hidden\nNoDisplay=true\n\\z");
    QFile file(m_file);
    if (!file.open(QIODevice::ReadOnly))
        return;
    const QByteArray now = file.readAll();
    // Whatever somebody else made of it is left alone.
    if (now != m_contents && ours.match(QString::fromUtf8(now)).hasMatch())
        write();
}

void Autostart::follow(Settings *settings) const {
    correct();
    settings->setStartAtLogin(enabled());
    QObject::connect(settings, &Settings::changed, settings, [*this, settings, was = settings->startAtLogin()]() mutable {
        const bool wanted = settings->startAtLogin();
        // Any other setting changes nothing about it.
        QString problem;
        if (wanted != std::exchange(was, wanted) && !set(wanted, &problem))
            emit settings->saveFailed(problem);
        if (const bool now = enabled(); now != wanted) {
            was = now;
            settings->setStartAtLogin(now);
        }
    });
}
