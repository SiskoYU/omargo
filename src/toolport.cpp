#include "toolport.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QLocalSocket>

#include <cerrno>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace {

const char asTools[] = "tools", asHook[] = "hook";
// Of a line, in bytes. What comes in is what an AI wrote, not a picture.
constexpr qint64 longest = 8 * 1024 * 1024;

QByteArray line(const QJsonObject &object) { return QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n'; }

QJsonObject no(const QString &why) { return {{"decision", "deny"}, {"reason", why}}; }

bool writeAll(int to, const char *data, qsizetype size) {
    while (size > 0) {
        const ssize_t some = ::write(to, data, size);
        if (some < 0 && errno == EINTR)
            continue;
        if (some <= 0)
            return false;
        data += some;
        size -= some;
    }
    return true;
}

int connectTo(const QString &socket) {
    const int descriptor = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    qstrncpy(address.sun_path, QFile::encodeName(socket).constData(), sizeof address.sun_path);
    if (::connect(descriptor, reinterpret_cast<const sockaddr *>(&address), sizeof address) == 0)
        return descriptor;
    ::close(descriptor);
    return -1;
}

// Everything that comes in on either side goes out on the other, until one ends.
int carry(int socket) {
    pollfd ends[]{{STDIN_FILENO, POLLIN, 0}, {socket, POLLIN, 0}};
    char buffer[64 * 1024];
    for (;;) {
        if (::poll(ends, 2, -1) < 0) {
            if (errno == EINTR)
                continue;
            return 1;
        }
        for (int i = 0; i < 2; ++i) {
            if (!ends[i].revents)
                continue;
            const ssize_t some = ::read(ends[i].fd, buffer, sizeof buffer);
            if (some < 0 && errno == EINTR)
                continue;
            if (some <= 0 || !writeAll(i ? STDOUT_FILENO : socket, buffer, some))
                return 0;
        }
    }
}

QByteArray readAll(int from, bool oneLine) {
    QByteArray all;
    char buffer[16 * 1024];
    while (all.size() < longest && !(oneLine && all.endsWith('\n'))) {
        const ssize_t some = ::read(from, buffer, sizeof buffer);
        if (some < 0 && errno == EINTR)
            continue;
        if (some <= 0)
            break;
        all.append(buffer, some);
    }
    return all;
}

} // namespace

// A program may start this without any of what a desktop app needs, so it does
// without all of that.
int ToolPort::bridge(const QStringList &arguments) {
    const QString as = arguments.value(1);
    const bool hook = as == QLatin1String(asHook);
    const int socket = connectTo(arguments.value(0));
    if (!hook) {
        if (socket < 0 || as != QLatin1String(asTools) || !writeAll(socket, "tools\n", 6))
            return 1;
        return carry(socket);
    }
    // Some programs take a question that failed for a yes.
    QByteArray answer;
    const QJsonDocument question = QJsonDocument::fromJson(readAll(STDIN_FILENO, false));
    if (socket >= 0 && question.isObject()) {
        const QByteArray asked = "hook\n" + line(question.object());
        if (writeAll(socket, asked.constData(), asked.size()))
            answer = readAll(socket, true);
    }
    if (!QJsonDocument::fromJson(answer).isObject())
        answer = line(no("Omargo isn't there to ask."));
    writeAll(STDOUT_FILENO, answer.constData(), answer.size());
    return 0;
}

bool ToolPort::open(const QString &socket, const QJsonArray &tools) {
    m_tools = tools;
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    connect(&m_server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *client = m_server.nextPendingConnection())
            welcome(client);
    });
    return m_server.listen(socket);
}

void ToolPort::addWords(const QString &tool, const QString &words) {
    for (qsizetype i = 0; i < m_tools.size(); ++i) {
        QJsonObject one = m_tools[i].toObject();
        if (one["name"] != tool)
            continue;
        one["description"] = one["description"].toString() + ' ' + words;
        m_tools[i] = one;
    }
}

bool ToolPort::has(const QString &tool) const {
    for (const QJsonValue &one : m_tools)
        if (one["name"].toString() == tool)
            return true;
    return false;
}

void ToolPort::welcome(QLocalSocket *client) {
    connect(client, &QLocalSocket::readyRead, this, [this, client] { read(client); });
    connect(client, &QLocalSocket::disconnected, client, &QObject::deleteLater);
    read(client);
}

void ToolPort::read(QLocalSocket *client) {
    const QPointer<ToolPort> alive(this);
    const QPointer<QLocalSocket> there(client);
    while (alive && !m_closed && there && client->canReadLine()) {
        const QByteArray text = client->readLine(longest);
        // The first line says what it is here for.
        if (client->objectName().isEmpty()) {
            client->setObjectName(QString::fromUtf8(text.trimmed()));
            continue;
        }
        const QJsonObject message = QJsonDocument::fromJson(text).object();
        if (client->objectName() == QLatin1String(asTools)) {
            receive(client, message);
        } else {
            const Decide decide = [there](const QJsonObject &decision) {
                if (there)
                    send(there, decision);
            };
            if (onHook)
                onHook(message, decide);
            else
                decide(no("Omargo doesn't allow this."));
        }
    }
}

void ToolPort::send(QLocalSocket *client, const QJsonObject &message) { client->write(line(message)); }

void ToolPort::receive(QLocalSocket *client, const QJsonObject &message) {
    const QString method = message["method"].toString();
    const QJsonValue id = message["id"];
    const auto reply = [client, &id](const QJsonObject &result) { send(client, {{"jsonrpc", "2.0"}, {"id", id}, {"result", result}}); };

    if (method == "notifications/cancelled") {
        for (auto call = m_calls.begin(); call != m_calls.end();)
            call = call->client == client && call->id == message["params"]["requestId"] ? m_calls.erase(call) : std::next(call);
    } else if (!message.contains("id")) {
        return; // Something else it wants to be known.
    } else if (method == "initialize") {
        const QString version = QCoreApplication::applicationVersion();
        reply({{"protocolVersion", message["params"]["protocolVersion"].toString("2025-06-18")},
               {"capabilities", QJsonObject{{"tools", QJsonObject()}}},
               {"serverInfo", QJsonObject{{"name", "omargo"}, {"version", version.isEmpty() ? "0" : version}}}});
    } else if (method == "ping") {
        reply({});
    } else if (method == "tools/list") {
        QJsonArray tools;
        for (const QJsonValue &tool : std::as_const(m_tools))
            tools.append(QJsonObject{{"name", tool["name"]}, {"description", tool["description"]}, {"inputSchema", tool["parameters"]}});
        reply({{"tools", tools}});
        if (!std::exchange(m_known, true))
            emit toolsKnown();
    } else if (method == "tools/call") {
        call(client, message);
    } else {
        send(client, {{"jsonrpc", "2.0"}, {"id", id}, {"error", QJsonObject{{"code", -32601}, {"message", "Omargo doesn't do this."}}}});
    }
}

void ToolPort::call(QLocalSocket *client, const QJsonObject &message) {
    const QString callId = QString("call-%1").arg(++m_lastCall), name = message["params"]["name"].toString();
    m_calls.insert(callId, {client, message["id"]});
    if (!has(name))
        return answer(callId, {"There is no such tool.", {}}, false);
    QJsonObject arguments = message["params"]["arguments"].toObject();
    // Antigravity has its AI say what a call is for, in fields it adds to every tool.
    for (const QJsonValue &tool : std::as_const(m_tools))
        if (tool["name"] == name)
            for (const char *extra : {"toolSummary", "toolAction"})
                if (!tool["parameters"]["properties"].toObject().contains(QLatin1String(extra)))
                    arguments.remove(QLatin1String(extra));
    emit called(callId, name, arguments);
}

void ToolPort::answer(const QString &callId, const Engine::Message &result, bool ok) {
    const Call call = m_calls.take(callId);
    if (!call.client)
        return;
    QJsonArray content{QJsonObject{{"type", "text"}, {"text", result.text}}};
    for (const Engine::Picture &picture : result.pictures)
        content.append(QJsonObject{{"type", "image"}, {"data", QString::fromLatin1(picture.data.toBase64())}, {"mimeType", picture.mimeType}});
    send(call.client, {{"jsonrpc", "2.0"}, {"id", call.id}, {"result", QJsonObject{{"content", content}, {"isError", !ok}}}});
}

void ToolPort::drop() {
    const QStringList open = m_calls.keys();
    for (const QString &callId : open)
        answer(callId, {"The user stopped this.", {}}, false);
}
