#pragma once

#include <QJsonObject>
#include <QLocalServer>
#include <QObject>
#include <QStringList>
#include <functional>
#include <optional>

class QLocalSocket;
class QTextStream;

// The command line, and what it talks to: the one Omargo that is running,
// over a socket in XDG_RUNTIME_DIR that only this user can open.
class Cli : public QObject {
    Q_OBJECT

public:
    // Commands open something, ask something or stop something. There is
    // deliberately none that answers a confirmation: any program of this user
    // can send commands, and none of them may approve a risky step. Only the
    // person at the keyboard can.
    struct Command {
        QString name; // open, toggle, listen, talk, talk-end, ask, stop, settings, status, debug or quit.
        QString text; // What to ask. It counts as a request typed by the user, no more. For debug: on, off or mark.
        bool json = false;
    };

    explicit Cli(const QString &socket = {}, QObject *parent = nullptr);

    // Everything that needs no window, or that a running Omargo does: returns
    // the exit code. Nothing means: go on and start. Takes the arguments as
    // main() gets them, the program's name first, and is made to be called
    // before there is an application. --version needs setApplicationVersion().
    static std::optional<int> run(const QStringList &arguments, QTextStream &out, QTextStream &err);
    // Whether to start without opening the panel, as at login.
    static bool startsHidden(const QStringList &arguments);

    // Becomes the one that is running; fails when another one is.
    bool listen(QString *error = nullptr);
    // What `omargo status` tells.
    void setStatus(std::function<QJsonObject()> status) { m_status = std::move(status); }
    // Does what `omargo debug` asks, and tells how things are with the log then.
    void setDebug(std::function<QJsonObject(const QString &wish)> debug) { m_debug = std::move(debug); }

    // The icon in the bar stays connected: it asks to "watch", gets a line with
    // this for every change after that, and sends its clicks as commands.
    void setWatched(std::function<QJsonObject()> watched) { m_watched = std::move(watched); }
    void tellWatchers();
    // Those the user can see: the bar can be hidden, or have a film over it.
    int watchers() const { return m_watchers.size() - m_unseen.size(); }

signals:
    // Every command but status and debug, which are answered here.
    void received(const Cli::Command &command);
    void watchersChanged();

private:
    void welcome(QLocalSocket *client);
    void answer(QLocalSocket *client);
    void watch(QLocalSocket *client);

    QString m_socket;
    std::function<QJsonObject()> m_status, m_watched;
    std::function<QJsonObject(const QString &)> m_debug;
    QList<QLocalSocket *> m_watchers, m_unseen;
    QByteArray m_told;
    // Goes first: its connections end with it, and take themselves off the lists.
    QLocalServer m_server;
};
