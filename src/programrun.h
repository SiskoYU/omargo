#pragma once

#include <QJsonObject>
#include <QObject>
#include <QProcessEnvironment>
#include <QStringList>

#include <functional>

#include "toolport.h"

class QProcess;

// A program of somebody else that Omargo runs for an answer, such as Claude Code:
// the JSON lines to and from it, a folder with nothing in it to work in, and the
// port with Omargo's tools.
//
// It is the program as its maker made it, with the user's own sign-in, which
// Omargo never sees.
class ProgramRun : public QObject {
public:
    ProgramRun(const QString &program, QObject *parent);
    ~ProgramRun() override { letGo(); }

    // It sent a line, or it ended, or there was no such program. Set these before start().
    std::function<void(const QJsonObject &message)> onMessage;
    std::function<void(bool missing)> onGone;

    // Makes the folder and opens the port. False when that can't be done.
    bool prepare(const QJsonArray &tools);
    QString folder() const { return m_folder; }
    ToolPort *port() const { return m_port; }
    // Puts a file in the folder.
    bool write(const QString &name, const QByteArray &text) const;

    void start(const QStringList &arguments, const QProcessEnvironment &environment);
    void send(const QJsonObject &message);
    // Ends it without waiting, and calls nothing any more.
    void close() {
        m_port->close();
        letGo();
        deleteLater();
    }

    // What the program keeps of this conversation on this PC, to be thrown away
    // once it has ended: files and folders, and a command of its own for the rest.
    struct Traces {
        QStringList paths;
        QStringList command;
    };
    void remember(const Traces &traces);

    // The user's environment without the variables that begin with one of these. They
    // can have a program send everything to another server, or to a key that is paid for.
    static QProcessEnvironment environmentWithout(const QStringList &beginnings);
    // One of the variables that the program works with. A launcher in front of it can have
    // set another one than Omargo did, so only ask once the program itself has answered.
    QString variable(const QByteArray &name) const;
    // Tells one running program apart from every other, also from one before the PC was
    // started again. Empty when there is none with this number.
    static QByteArray whoIs(qint64 pid);

    // An Omargo that quits doesn't see its programs end any more, and what they keep can only
    // be thrown away after that. So it leaves that to a process of its own, and this is all
    // that one does, for main(). Returns the exit code.
    static int cleanUpAfter(const QByteArray &owner);

private:
    void read();
    void letGo();
    void gone(bool missing) {
        if (m_process)
            onGone(missing);
    }
    static QString place();
    static QStringList folders();
    static void clean(const QString &folder);
    static void cleanUpAfterBefore();
    static void leaveTheCleaning();

    QString m_program, m_folder;
    ToolPort *m_port;
    QProcess *m_process = nullptr;
};
