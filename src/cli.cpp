#include "cli.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QLockFile>
#include <QTextStream>
#include <QTimer>
#include <cerrno>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>
#include <utility>

namespace {

constexpr int longest = 64 * 1024; // Of a line, in bytes.

const QStringList &names() {
    static const QStringList all{"open", "toggle", "listen", "talk", "talk-end", "ask", "stop", "settings", "status", "debug", "quit"};
    return all;
}

QString defaultSocket() {
    // Without it Qt would settle for a folder in /tmp, where others can get in
    // the way.
    const QString folder = qEnvironmentVariable("XDG_RUNTIME_DIR");
    return folder.isEmpty() ? QString() : folder + "/omargo.sock";
}

QByteArray line(const QJsonObject &object) { return QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n'; }

// The asking side of the socket. A shortcut runs this on every press, so it
// does without an application and an event loop.
class Connection {
public:
    enum State { Open, Absent, Stuck };

    explicit Connection(const QString &path) : m_descriptor(::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0)) {
        const timeval patience{3, 0};
        ::setsockopt(m_descriptor, SOL_SOCKET, SO_SNDTIMEO, &patience, sizeof patience);
        ::setsockopt(m_descriptor, SOL_SOCKET, SO_RCVTIMEO, &patience, sizeof patience);
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        qstrncpy(address.sun_path, QFile::encodeName(path).constData(), sizeof address.sun_path);
        if (::connect(m_descriptor, reinterpret_cast<const sockaddr *>(&address), sizeof address) == 0)
            m_state = Open;
        else // A socket nobody listens at is what a crash leaves behind.
            m_state = errno == ENOENT || errno == ECONNREFUSED ? Absent : Stuck;
    }
    ~Connection() { ::close(m_descriptor); }
    Q_DISABLE_COPY(Connection)

    State state() const { return m_state; }

    // Empty when there is no answer.
    QJsonObject ask(const QByteArray &request) {
        QByteArray answer;
        for (qsizetype sent = 0; sent < request.size();) {
            const ssize_t some = ::send(m_descriptor, request.constData() + sent, request.size() - sent, MSG_NOSIGNAL);
            if (some <= 0)
                return {};
            sent += some;
        }
        while (!answer.endsWith('\n') && answer.size() < longest) {
            char buffer[4096];
            const ssize_t some = ::recv(m_descriptor, buffer, sizeof buffer, 0);
            if (some <= 0)
                return {};
            answer.append(buffer, some);
        }
        return QJsonDocument::fromJson(answer).object();
    }

private:
    int m_descriptor;
    State m_state;
};

bool isThisUser(const QLocalSocket *client) {
    ucred peer{};
    socklen_t size = sizeof peer;
    return ::getsockopt(client->socketDescriptor(), SOL_SOCKET, SO_PEERCRED, &peer, &size) == 0
        && peer.uid == ::geteuid();
}

QString help() {
    const QList<std::pair<QString, QString>> commands{
        {"omargo", Cli::tr("Start Omargo, or open its panel when it is running")},
        {"omargo start --hidden", Cli::tr("Start without opening the panel, for when you log in")},
        {"omargo toggle", Cli::tr("Open or close the panel")},
        {"omargo listen", Cli::tr("Listen to everything you say from now on, or stop that")},
        {"omargo talk", Cli::tr("Listen to one thing")},
        {"omargo talk-end", Cli::tr("Do what was said since then")},
        {"omargo ask <text>", Cli::tr("Ask for something, as if you typed it")},
        {"omargo stop", Cli::tr("Stop what Omargo is doing")},
        {"omargo settings", Cli::tr("Open the settings")},
        {"omargo status [--json]", Cli::tr("Tell what Omargo is doing")},
        {"omargo debug [on|off]", Cli::tr("Keep a log of everything it does, for when something goes wrong")},
        {"omargo debug mark", Cli::tr("Mark in that log that something went wrong just now")},
        {"omargo quit", Cli::tr("Quit Omargo")},
        {"omargo --help", Cli::tr("Show this list")},
        {"omargo --version", Cli::tr("Show the version")},
    };
    QString text = Cli::tr("Omargo points at things on your screen, or does them for you.") + "\n\n";
    for (const auto &[command, meaning] : commands)
        text += "  " + command.leftJustified(24) + meaning + '\n';
    return text + '\n'
        + Cli::tr("What you ask this way is treated like anything you type: Omargo still asks you before a risky step. "
                  "No command can answer that question for you.")
        + '\n';
}

QString aboutDebugging(const QJsonObject &log, const QString &wish) {
    const QString path = log.value("path").toString(), problem = log.value("problem").toString();
    if (!problem.isEmpty())
        return problem + '\n';
    if (!log.value("on").toBool())
        return (wish == "mark" ? Cli::tr("The debug log is off, so there is nothing to mark. Turn it on with: %1").arg("omargo debug on")
                : path.isEmpty() ? Cli::tr("The debug log is off.") : Cli::tr("The debug log is off. The last one is %1").arg(path)) + '\n';
    return (wish == "mark" ? Cli::tr("Marked in %1").arg(path) : Cli::tr("The debug log is on: %1").arg(path)) + '\n'
        + Cli::tr("Read it before you share it. Nothing sends it anywhere.") + '\n';
}

QString describe(const QJsonObject &status) {
    QString text = Cli::tr("Omargo is running.") + '\n';
    for (auto it = status.begin(); it != status.end(); ++it)
        if (const QString value = it.value().toVariant().toString(); !value.isEmpty())
            text += "  " + it.key() + ": " + value + '\n';
    return text;
}

} // namespace

Cli::Cli(const QString &socket, QObject *parent)
    : QObject(parent), m_socket(socket.isEmpty() ? defaultSocket() : socket) {
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    connect(&m_server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *client = m_server.nextPendingConnection())
            welcome(client);
    });
}

bool Cli::startsHidden(const QStringList &arguments) { return arguments.mid(1) == QStringList{"start", "--hidden"}; }

std::optional<int> Cli::run(const QStringList &arguments, QTextStream &out, QTextStream &err) {
    const QString word = arguments.value(1);
    const QStringList rest = arguments.mid(2);
    if (word == "--help" || word == "-h" || word == "help") {
        out << help();
        return 0;
    }
    if (word == "--version") {
        out << "omargo " << QCoreApplication::applicationVersion() << '\n';
        return 0;
    }

    const auto fail = [&err](const QString &message) {
        err << message << '\n';
        return 1;
    };
    const bool starting = word.isEmpty() || word == "start", asking = word == "ask";
    const bool debugging = word == "debug" && (rest.isEmpty() || rest == QStringList{"on"} || rest == QStringList{"off"} || rest == QStringList{"mark"});
    const Command command{starting ? "open" : word, asking || debugging ? rest.join(' ').trimmed() : QString(),
                          word == "status" && rest == QStringList{"--json"}};
    if (word == "open" || !names().contains(command.name)
        || !(rest.isEmpty() || asking || debugging || command.json || startsHidden(arguments)))
        return fail(tr("Omargo doesn't know \"%1\". See what it can do with: %2")
                        .arg(arguments.mid(1).join(' '), "omargo --help"));
    if (asking && command.text.isEmpty())
        return fail(tr("Say what you want to ask, for example: %1").arg("omargo ask " + tr("where do I change the volume")));
    const QString socket = defaultSocket();
    if (socket.isEmpty())
        return fail(tr("Omargo needs your desktop session, and there is none here (XDG_RUNTIME_DIR isn't set)."));

    QJsonObject request{{"command", command.name}};
    if (asking || debugging)
        request["text"] = command.text;
    const QByteArray message = line(request);
    if (message.size() > longest)
        return fail(tr("That is too long to ask. Keep it under 64 KB."));

    Connection connection(socket);
    if (connection.state() == Connection::Absent) {
        // The settings are in the launcher too, where nobody would see it say
        // that Omargo isn't running. And the icon in the bar starts it.
        if (starting || command.name == "settings" || command.name == "listen")
            return std::nullopt;
        if (command.json)
            out << line({{"running", false}});
        return fail(tr("Omargo isn't running. Start it with: %1").arg("omargo"));
    }
    if (startsHidden(arguments)) // It is running, which is all that was asked.
        return 0;

    const QJsonObject answer = connection.state() == Connection::Open ? connection.ask(message) : QJsonObject();
    if (answer.value("ok").toBool()) {
        QJsonObject status = answer.value("status").toObject();
        if (command.json) {
            status["running"] = true;
            out << line(status);
        } else if (command.name == "status") {
            out << describe(status);
        } else if (debugging) {
            out << aboutDebugging(status, command.text);
            return status.value("problem").toString().isEmpty() && (command.text != "mark" || status.value("on").toBool()) ? 0 : 1;
        }
        return 0;
    }
    if (answer.isEmpty())
        return fail(tr("Omargo is running but doesn't answer. Try again in a moment."));
    return fail(tr("The Omargo that is running doesn't know that. Quit it, start it again, and try once more."));
}

bool Cli::listen(QString *error) {
    const auto refuse = [error](const QString &message) {
        if (error)
            *error = message;
        return false;
    };
    if (m_socket.isEmpty())
        return refuse(tr("Omargo needs your desktop session, and there is none here (XDG_RUNTIME_DIR isn't set)."));

    // Two that start at the same moment take turns here. Otherwise both could
    // find the socket of a crash, and one would throw the other's away.
    QLockFile turn(m_socket + ".lock");
    if (!turn.tryLock(3000))
        return refuse(tr("Omargo couldn't make its socket: %1").arg(m_socket));
    if (Connection(m_socket).state() != Connection::Absent)
        return refuse(tr("Omargo is already running."));
    QLocalServer::removeServer(m_socket);
    if (!m_server.listen(m_socket))
        return refuse(tr("Omargo couldn't make its socket: %1").arg(m_server.errorString()));
    return true;
}

void Cli::welcome(QLocalSocket *client) {
    connect(client, &QLocalSocket::disconnected, client, &QObject::deleteLater);
    // The folder and the socket already keep others out. This holds when
    // somebody has loosened their permissions.
    if (!isThisUser(client)) {
        client->abort();
        return;
    }
    client->setReadBufferSize(longest);
    connect(client, &QLocalSocket::readyRead, this, [this, client] { answer(client); });
    // Nobody keeps a connection open for nothing.
    QTimer::singleShot(5000, client, [this, client] {
        if (!m_watchers.contains(client))
            client->abort();
    });
}

void Cli::watch(QLocalSocket *client) {
    m_watchers << client;
    connect(client, &QLocalSocket::disconnected, this, [this, client] {
        m_unseen.removeAll(client);
        if (m_watchers.removeAll(client))
            emit watchersChanged();
    });
    // This one knows nothing yet, whatever the last one was told.
    m_told.clear();
    client->write(line(m_watched ? m_watched() : QJsonObject()));
    const auto read = [this, client] {
        while (client->canReadLine()) {
            const Command command{QJsonDocument::fromJson(client->readLine()).object().value("command").toString(), {}, false};
            if (command.name == "seen" || command.name == "unseen") {
                m_unseen.removeAll(client);
                if (command.name == "unseen")
                    m_unseen << client;
                emit watchersChanged();
            }
            if (names().contains(command.name) && command.name != "ask" && command.name != "status" && command.name != "debug")
                emit received(command);
        }
        if (client->bytesAvailable() >= longest)
            client->abort();
    };
    connect(client, &QLocalSocket::readyRead, this, read);
    emit watchersChanged();
    // A click may have come right behind it.
    QTimer::singleShot(0, client, read);
}

void Cli::tellWatchers() {
    if (m_watchers.isEmpty() || !m_watched)
        return;
    const QByteArray now = line(m_watched());
    if (now == std::exchange(m_told, now))
        return;
    const QList<QLocalSocket *> all = m_watchers;
    for (QLocalSocket *client : all) {
        // One that stopped reading isn't waited for.
        if (client->bytesToWrite() > longest)
            client->abort();
        else
            client->write(now);
    }
}

void Cli::answer(QLocalSocket *client) {
    const bool whole = client->canReadLine();
    if (!whole && client->bytesAvailable() < longest)
        return;
    client->disconnect(this); // One line each.
    const QJsonObject request = whole ? QJsonDocument::fromJson(client->readLine()).object() : QJsonObject();
    if (request.value("command") == "watch") {
        watch(client);
        return;
    }
    const Command command{request.value("command").toString(), request.value("text").toString(), false};
    const bool known = names().contains(command.name) && (command.name == "debug" || (command.name == "ask") == !command.text.trimmed().isEmpty());

    QJsonObject reply{{"ok", known}};
    if (!known)
        reply["error"] = "unknown command";
    else if (command.name == "status")
        reply["status"] = m_status ? m_status() : QJsonObject();
    else if (command.name == "debug")
        reply["status"] = m_debug ? m_debug(command.text) : QJsonObject();
    client->write(line(reply));
    client->flush();
    client->disconnectFromServer();
    // Last, since it may quit the app, and whoever asked shouldn't wait for it.
    if (known && command.name != "status" && command.name != "debug")
        emit received(command);
}
