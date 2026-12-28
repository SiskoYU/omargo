#include "baricon.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>

namespace {

const QString id = QStringLiteral("omargo.status");

} // namespace

BarIcon::Places BarIcon::usual() {
    Places places;
    const QString own = QCoreApplication::applicationDirPath() + "/../share/omargo/omarchy-plugin/" + id;
    places.plugin = QFileInfo(own).isDir() ? QDir::cleanPath(own)
                                           : QStandardPaths::locate(QStandardPaths::GenericDataLocation, "omargo/omarchy-plugin/" + id, QStandardPaths::LocateDirectory);
    places.config = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/omarchy";
    return places;
}

BarIcon::BarIcon(const Places &places, QObject *parent) : QObject(parent), m_places(places) { refresh(); }

bool BarIcon::available() const {
    return !m_places.plugin.isEmpty() && QFileInfo(m_places.config).isDir() && !QStandardPaths::findExecutable(m_places.omarchy).isEmpty();
}

void BarIcon::refresh() {
    QFile file(m_places.config + "/shell.json");
    bool shown = false;
    if (QFileInfo::exists(link()) && file.open(QIODevice::ReadOnly)) {
        const QJsonObject layout = QJsonDocument::fromJson(file.readAll())["bar"]["layout"].toObject();
        for (const QJsonValue &section : layout)
            for (const QJsonValue &widget : section.toArray())
                shown = shown || widget["id"] == id || widget == id;
    }
    if (shown == m_shown)
        return;
    m_shown = shown;
    emit changed();
}

void BarIcon::set(bool shown) {
    if (m_busy)
        return;
    const QFileInfo there(link());
    QList<QStringList> commands;
    // Somebody who works on the plugin has a folder of their own there.
    if (shown && (there.isSymLink() || !there.exists())) {
        // Omargo may have been installed somewhere else since.
        if (there.symLinkTarget() != m_places.plugin) {
            QDir().mkpath(there.absolutePath());
            if ((there.isSymLink() && !QFile::remove(link())) || !QFile::link(m_places.plugin, link())) {
                finish(tr("Omargo couldn't write in %1.").arg(there.absolutePath()));
                return;
            }
        }
        commands << QStringList{m_places.shell, "shell", "rescanPlugins"};
    }
    commands << (shown ? QStringList{m_places.omarchy, "bar", "put", id} : QStringList{m_places.omarchy, "plugin", "disable", id});
    m_busy = true;
    m_problem.clear();
    emit changed();
    run(commands, shown);
}

void BarIcon::run(QList<QStringList> commands, bool wanted) {
    const QStringList command = commands.takeFirst();
    auto *process = new QProcess(this);
    QTimer::singleShot(20000, process, &QProcess::kill);
    const auto done = [this, process, commands, wanted] {
        process->deleteLater();
        const bool fine = process->error() != QProcess::FailedToStart && process->exitStatus() == QProcess::NormalExit && process->exitCode() == 0;
        const QString said = QString::fromUtf8(process->readAllStandardError()).trimmed().section('\n', -1).left(300);
        if (fine && !commands.isEmpty())
            run(commands, wanted);
        else
            await(wanted, said, fine ? 30 : 0);
    };
    connect(process, &QProcess::finished, this, done);
    connect(process, &QProcess::errorOccurred, this, [done](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            done();
    });
    process->start(command[0], command.mid(1));
}

void BarIcon::await(bool wanted, const QString &said, int tries) {
    refresh();
    if (m_shown != wanted && tries > 0) {
        QTimer::singleShot(100, this, [=, this] { await(wanted, said, tries - 1); });
        return;
    }
    if (!wanted && !m_shown && QFileInfo(link()).isSymLink())
        QFile::remove(link());
    finish(m_shown == wanted ? QString() : said.isEmpty() ? tr("Omarchy's bar didn't answer. Try again in a moment.") : said);
}

void BarIcon::finish(const QString &problem) {
    m_busy = false;
    m_problem = problem;
    emit changed();
}
