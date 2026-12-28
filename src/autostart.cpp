#include "autostart.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>

Autostart::Autostart(const QString &directory)
    : m_file((directory.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/autostart" : directory)
             + "/omargo.desktop") {}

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
    QDir().mkpath(QFileInfo(m_file).absolutePath());
    QSaveFile file(m_file);
    file.setDirectWriteFallback(false);
    const bool written = file.open(QIODevice::WriteOnly)
        && file.write("[Desktop Entry]\nType=Application\nName=Omargo\nIcon=omargo\nExec=omargo start --hidden\nNoDisplay=true\n") > 0 && file.commit();
    if (!written && error)
        *error = file.errorString();
    return written;
}
