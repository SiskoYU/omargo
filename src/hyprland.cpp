#include "hyprland.h"

#include <QDeadlineTimer>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QThread>

#include <algorithm>

#include <cerrno>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

namespace {

// How long it is asked again when it doesn't say whether the screen is locked.
constexpr int patience = 800;

// What the menus, launchers and panels that take the keyboard call themselves.
bool wantsKeys(const QString &name) {
    static const QRegularExpression known("menu|launcher|clipboard|emojis|image-selector|keyboard-panel$|reminders|dock-apps|polkit|fingerprint|rofi|wofi|fuzzel"
                                          "|walker|anyrun|tofi|logout");
    return known.match(name).hasMatch();
}

// What runs an app, and no app by itself.
bool onlyRunsApps(const QString &name) {
    static const QRegularExpression known("^(dotnet|mono|java|node|electron|python[0-9.]*|perl|ruby|gjs|gjs-console)$", QRegularExpression::CaseInsensitiveOption);
    return known.match(name).hasMatch();
}

QString defaultDirectory() {
    const QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR"), instance = qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE");
    return runtime.isEmpty() || instance.isEmpty() ? QString() : runtime + "/hypr/" + instance;
}

QRect box(const QJsonObject &from) {
    const QJsonArray at = from.value("at").toArray(), size = from.value("size").toArray();
    return {at.at(0).toInt(), at.at(1).toInt(), size.at(0).toInt(), size.at(1).toInt()};
}

} // namespace

Hyprland::Hyprland(const QString &directory, QObject *parent)
    : QObject(parent), m_directory(directory.isEmpty() ? defaultDirectory() : directory),
      m_blocks((directory.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::GenericStateLocation) : directory) + "/omarchy/monitors/workspaces") {
    m_reconnect.setSingleShot(true);
    m_reconnect.setInterval(1000);
    connect(&m_reconnect, &QTimer::timeout, this, &Hyprland::follow);
    connect(&m_events, &QLocalSocket::connected, this, &Hyprland::connected);
    connect(&m_events, &QLocalSocket::readyRead, this, &Hyprland::readEvents);
    // Both, since a refused connection never gets as far as disconnecting.
    connect(&m_events, &QLocalSocket::disconnected, &m_reconnect, qOverload<>(&QTimer::start));
    connect(&m_events, &QLocalSocket::errorOccurred, &m_reconnect, qOverload<>(&QTimer::start));
}

bool Hyprland::available() const { return !m_directory.isEmpty() && QFile::exists(m_directory + "/.socket.sock"); }

QByteArray Hyprland::request(const QByteArray &command) const {
    const QByteArray path = QFile::encodeName(m_directory + "/.socket.sock");
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (m_directory.isEmpty() || size_t(path.size()) >= sizeof address.sun_path)
        return {};
    std::copy(path.cbegin(), path.cend(), address.sun_path);

    const int socket = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (socket < 0)
        return {};
    const QDeadlineTimer deadline(answersWithin);
    // Connecting waits too when a stuck compositor has a queue at the door.
    const auto limit = [&deadline, socket] {
        const qint64 left = qMax(qint64(1), deadline.remainingTime()); // With 0 it would wait for good.
        const timeval most{time_t(left / 1000), suseconds_t(left % 1000 * 1000)};
        ::setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, &most, sizeof most);
    };
    // A helper of Omargo that ends, such as the one that reads the screen, sends a signal,
    // and that interrupts whatever waits here. It doesn't mean there is no answer.
    const auto uninterrupted = [&deadline](const auto &call) {
        auto result = call();
        while (result < 0 && errno == EINTR && !deadline.hasExpired())
            result = call();
        return result;
    };
    QByteArray answer;
    if (uninterrupted([&] { limit(); return ::connect(socket, reinterpret_cast<sockaddr *>(&address), sizeof address); }) == 0
        && uninterrupted([&] { limit(); return ::send(socket, command.constData(), size_t(command.size()), MSG_NOSIGNAL); }) == command.size()) {
        char buffer[16384];
        pollfd waiting{socket, POLLIN, 0};
        while (uninterrupted([&] { return ::poll(&waiting, 1, int(deadline.remainingTime())); }) > 0) {
            const ssize_t count = uninterrupted([&] { return ::read(socket, buffer, sizeof buffer); });
            if (count <= 0)
                break;
            answer.append(buffer, count);
        }
    }
    ::close(socket);
    return answer;
}

QJsonDocument Hyprland::read(const QByteArray &command) const {
    // A program can put bytes in its title that are no text. One of those, and
    // none of the answer would be read.
    return QJsonDocument::fromJson(QString::fromUtf8(request(command)).toUtf8());
}

// By monitor. Each line of the file is a number, a monitor that is connected or
// nothing, and what kind of monitor it is.
static QHash<QString, int> blocksIn(const QString &path) {
    QHash<QString, int> blocks;
    QFile file(path);
    if (file.open(QIODevice::ReadOnly))
        for (const QString &line : QString::fromUtf8(file.read(65536)).split('\n'))
            if (const QStringList fields = line.split('\t'); fields.size() >= 3 && !fields[1].isEmpty())
                blocks.insert(fields[1], fields[0].toInt());
    return blocks;
}

QList<Monitor> Hyprland::monitors() const { return monitorsIn(read("j/monitors")); }

QList<Monitor> Hyprland::monitorsIn(const QJsonDocument &answer) const {
    QList<Monitor> found;
    const QHash<QString, int> blocks = blocksIn(m_blocks);
    for (const QJsonValue &value : answer.array()) {
        const QJsonObject from = value.toObject();
        if (from.value("disabled").toBool())
            continue;
        Monitor monitor;
        monitor.id = from.value("id").toInt();
        monitor.name = from.value("name").toString();
        monitor.scale = from.value("scale").toDouble(1);
        monitor.focused = from.value("focused").toBool();
        monitor.workspace = from.value("activeWorkspace").toObject().value("name").toString();
        monitor.specialWorkspace = from.value("specialWorkspace").toObject().value("name").toString();
        // Hyprland gives the panel's own pixels. On its side (an odd transform)
        // width and height trade places, and the layout is in scaled units.
        QSize size(from.value("width").toInt(), from.value("height").toInt());
        if (from.value("transform").toInt() % 2)
            size.transpose();
        monitor.geometry = QRect(QPoint(from.value("x").toInt(), from.value("y").toInt()),
                                 QSize(qRound(size.width() / monitor.scale), qRound(size.height() / monitor.scale)));
        monitor.block = blocks.value(monitor.name, -1);
        found << monitor;
    }
    return found;
}

QJsonDocument Hyprland::readAgain(const QByteArray &command) const {
    const QDeadlineTimer most(patience);
    for (;;) {
        const QJsonDocument answer = read(command);
        if (!answer.isNull() || most.hasExpired() || !available())
            return answer;
        QThread::msleep(20);
    }
}

QList<Window> Hyprland::windows() const { return windows(monitors()); }

std::optional<QList<Window>> Hyprland::knownWindows() const {
    // Without the monitors nobody can tell which windows can be seen.
    const QList<Monitor> monitors = monitorsIn(readAgain("j/monitors"));
    if (monitors.isEmpty())
        return std::nullopt;
    const QJsonDocument answer = readAgain("j/clients");
    if (!answer.isArray())
        return std::nullopt;
    return windowsIn(answer, monitors);
}

QList<Window> Hyprland::windows(const QList<Monitor> &monitors, bool *known) const {
    const QJsonDocument answer = read("j/clients");
    if (known)
        *known = answer.isArray();
    return windowsIn(answer, monitors);
}

QList<Window> Hyprland::windowsIn(const QJsonDocument &answer, const QList<Monitor> &monitors) {
    QList<Window> found;
    for (const QJsonValue &value : answer.array()) {
        const QJsonObject from = value.toObject();
        if (!from.value("mapped").toBool() || from.value("hidden").toBool())
            continue;
        Window window;
        window.address = from.value("address").toString();
        window.stableId = from.value("stableId").toString();
        window.pid = from.value("pid").toInteger();
        window.appClass = from.value("class").toString();
        window.title = from.value("title").toString();
        window.geometry = box(from);
        window.workspace = from.value("workspace").toObject().value("name").toString();
        window.monitor = from.value("monitor").toInt();
        window.floating = from.value("floating").toBool();
        window.fullscreen = from.value("fullscreen").toInt() > 0;
        window.xwayland = from.value("xwayland").toBool();
        window.overFullscreen = from.contains("allowedOverFullscreen") ? from.value("allowedOverFullscreen").toBool()
                                                                        : window.floating || from.value("pinned").toBool();
        window.focusOrder = from.value("focusHistoryID").toInt();
        window.focused = window.focusOrder == 0;
        // Hyprland's own "visible" is true for windows in a closed scratchpad too.
        for (const Monitor &monitor : monitors) {
            if (monitor.id != window.monitor)
                continue;
            window.scale = monitor.scale;
            window.onScreen = from.value("pinned").toBool() || window.workspace == monitor.workspace
                || (!monitor.specialWorkspace.isEmpty() && window.workspace == monitor.specialWorkspace);
        }
        found << window;
    }
    std::sort(found.begin(), found.end(), [](const Window &a, const Window &b) { return a.focusOrder < b.focusOrder; });
    // One process is one app, so another window of it tells which.
    for (Window &window : found) {
        if (window.pid <= 0 || !onlyRunsApps(window.appClass))
            continue;
        const auto owner = std::find_if(found.cbegin(), found.cend(), [&](const Window &other) {
            return other.pid == window.pid && !other.appClass.isEmpty() && !onlyRunsApps(other.appClass);
        });
        if (owner != found.cend())
            window.ownerClass = owner->appClass;
    }
    // A fullscreen window covers the rest of its workspace, but for what was
    // opened or pinned over it.
    for (const Window &top : std::as_const(found))
        if (top.fullscreen && top.onScreen)
            for (Window &other : found)
                if (other.workspace == top.workspace && !other.isSame(top) && other.focusOrder > top.focusOrder
                    && !other.overFullscreen)
                    other.onScreen = false;
    return found;
}

std::optional<QPoint> Hyprland::cursor() const {
    const QJsonObject from = read("j/cursorpos").object();
    if (!from.contains("x") || !from.contains("y"))
        return {};
    return QPoint(from.value("x").toInt(), from.value("y").toInt());
}

QString Hyprland::front() const {
    const QJsonDocument answer = read("j/activewindow");
    return answer.isObject() ? answer.object().value("address").toString("") : QString();
}

double Hyprland::zoom() const { return read("j/getoption cursor:zoom_factor").object().value("float").toDouble(1); }

std::optional<QString> Hyprland::overlay() const {
    const QJsonDocument answer = readAgain("j/layers");
    if (!answer.isObject())
        return std::nullopt;
    const QJsonObject monitors = answer.object();
    for (const QJsonValue &monitor : monitors) {
        const QJsonObject levels = monitor.toObject().value("levels").toObject();
        for (const char *level : {"3", "2"})
            for (const QJsonValue &layer : levels.value(QLatin1String(level)).toArray())
                if (const QString name = layer.toObject().value("namespace").toString(); wantsKeys(name))
                    return name;
    }
    return QString();
}

Hyprland::Devices Hyprland::devices() const {
    const QJsonObject from = read("j/devices").object();
    const auto names = [&from](const char *kind) {
        QStringList found;
        for (const QJsonValue &device : from.value(QLatin1String(kind)).toArray())
            found << device.toObject().value("name").toString();
        return found;
    };
    return {names("keyboards"), names("mice")};
}

bool Hyprland::locked(bool *known) const {
    const QDeadlineTimer most(patience);
    for (;;) {
        const QJsonValue answer = read("j/locked").object().value("locked");
        if (known)
            *known = answer.isBool();
        if (answer.isBool() || most.hasExpired() || !available())
            return answer.toBool(true);
        QThread::msleep(20);
    }
}

void Hyprland::askLocked(QObject *who, const std::function<void(bool, bool)> &then, QDeadlineTimer most) const {
    auto *socket = new QLocalSocket(who);
    connect(socket, &QLocalSocket::connected, socket, [socket] { socket->write("j/locked"); });
    // Hyprland closes the connection behind its answer.
    connect(socket, &QLocalSocket::stateChanged, socket, [this, socket, who, then, most](QLocalSocket::LocalSocketState state) {
        if (state != QLocalSocket::UnconnectedState)
            return;
        socket->disconnect();
        socket->deleteLater();
        const QJsonValue answer = QJsonDocument::fromJson(socket->readAll()).object().value("locked");
        if (answer.isBool() || most.hasExpired())
            then(answer.toBool(true), answer.isBool());
        else
            QTimer::singleShot(100, who, [this, who, then, most] { askLocked(who, then, most); });
    });
    QTimer::singleShot(int(most.remainingTime()), socket, [socket] { socket->abort(); });
    socket->connectToServer(m_directory + "/.socket.sock");
}

bool Hyprland::dispatch(const QString &lua, QString *error) const {
    const QByteArray answer = request("/dispatch " + lua.toUtf8()).trimmed();
    if (error)
        *error = answer == "ok" ? QString() : QString::fromUtf8(answer);
    return answer == "ok";
}

bool Hyprland::evaluate(const QString &lua, QString *error) const {
    const QByteArray answer = request("/eval " + lua.toUtf8()).trimmed();
    if (error)
        *error = answer == "ok" ? QString() : QString::fromUtf8(answer);
    return answer == "ok";
}

// Lua that does something while the pointer stays where the user has it.
static QString inPlace(const QString &lua) {
    return "local warps = hl.get_config(\"cursor.no_warps\") "
           "hl.config({ cursor = { no_warps = true } }) " + lua + "hl.config({ cursor = { no_warps = warps } })";
}

bool Hyprland::focusInPlace(const QString &address) const {
    return evaluate(inPlace("hl.dispatch(hl.dsp.focus({ window = " + quoted("address:" + address) + " })) "));
}

std::optional<QString> Hyprland::keysOverlay() const {
    const std::optional<QString> there = overlay();
    if (!there || there->isEmpty())
        return there;
    // How much each wants the keys (0 not at all, 1 always, 2 when it is chosen) only Lua
    // tells. A line for each that has them. One on another monitor that takes them when it
    // is chosen has lost them to the window in front there, if that came after it; which
    // gets them once more, so that this is certain and no guess.
    const QByteArray question = "/repl local left, window, here = " + QByteArray(m_windowCameLast && isFollowing() ? "true" : "false")
        + ", hl.get_active_window(), hl.get_active_monitor() "
          "left = left and window and window.monitor and here and window.monitor.name == here.name "
          "local told, lost = \"keys\", false "
          "for _, layer in ipairs(hl.get_layers()) do local wants, on = layer.keyboard_interactivity, layer.monitor "
          "local without = left and wants == 2 and on and on.name ~= here.name lost = lost or without "
          "if layer.mapped and wants ~= 0 and not without then told = told .. \"\\n\" .. layer.namespace end end "
          "if lost then " + inPlace("hl.dispatch(hl.dsp.focus({ window = \"address:\" .. window.address })) ").toUtf8() + " end return told";
    const QDeadlineTimer most(patience);
    QByteArray answer = request(question);
    while (answer.isEmpty() && !most.hasExpired()) {
        QThread::msleep(20);
        answer = request(question);
    }
    if (answer.isEmpty())
        return std::nullopt;
    const QStringList lines = QString::fromUtf8(answer).split('\n');
    // An older Hyprland doesn't know that question. Then it is any that is there.
    if (lines.first().trimmed() != "keys")
        return there;
    for (const QString &name : lines.mid(1))
        if (wantsKeys(name))
            return name.trimmed();
    return QString();
}

bool Hyprland::goTo(const QString &monitor, const QString &workspace) const {
    bool numbered = false;
    workspace.toInt(&numbered);
    // An empty workspace is gone once nobody looks at it, and comes back on the
    // monitor in use, so that is the first to go to.
    return evaluate(inPlace("hl.dispatch(hl.dsp.focus({ monitor = " + quoted(monitor) + " })) "
                            "hl.dispatch(hl.dsp.focus({ workspace = " + quoted(numbered ? workspace : "name:" + workspace) + " })) "));
}

QString Hyprland::quoted(const QString &text) {
    // Bytes rather than characters: Lua's \ddd escapes are bytes, and anything
    // but plain letters, digits and spaces is written as one.
    QString lua = "\"";
    for (const char character : text.toUtf8()) {
        const uchar byte = uchar(character);
        if ((byte >= '0' && byte <= '9') || (byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z') || byte == ' '
            || byte == '_' || byte == ':' || byte == '-' || byte == '.')
            lua += QLatin1Char(character);
        else
            lua += QStringLiteral("\\%1").arg(byte, 3, 10, QLatin1Char('0'));
    }
    return lua + '"';
}

QString Hyprland::moveWindow(const QString &address, const QString &where) {
    bool numbered = false;
    const int number = where.toInt(&numbered);
    if (!numbered)
        return "hl.dsp.window.move({ monitor = " + quoted(where) + ", follow = true, window = " + quoted("address:" + address) + " })";
    // As in toWorkspace(): the third workspace of this monitor may be number 13.
    const QString own = number > 10 ? QString() : QString("local here = hl.get_active_monitor() "
                                                          "if here and o and o.workspaces and o.workspaces.workspace_id then "
                                                          "id = tostring(o.workspaces.workspace_id(here, %1)) end ").arg(number);
    return "function() local id = " + quoted(QString::number(number)) + ' ' + own
        + "hl.dispatch(hl.dsp.window.move({ workspace = id, follow = true, window = " + quoted("address:" + address) + " })) end";
}

QRect Hyprland::layout(const QList<Monitor> &monitors) {
    QRect all;
    for (const Monitor &monitor : monitors)
        all |= monitor.geometry;
    return all;
}

void Hyprland::follow() {
    if (m_events.state() != QLocalSocket::UnconnectedState)
        return;
    if (available())
        m_events.connectToServer(m_directory + "/.socket2.sock", QIODevice::ReadOnly);
    else
        m_reconnect.start();
}

void Hyprland::readEvents() {
    while (m_events.canReadLine()) {
        const QString line = QString::fromUtf8(m_events.readLine()).chopped(1);
        const qsizetype split = line.indexOf(">>");
        if (split <= 0)
            continue;
        const QString name = line.left(split), data = line.mid(split + 2);
        if (name == "openlayer" && wantsKeys(data))
            m_windowCameLast = false;
        else if (name == "activewindowv2" && !data.isEmpty())
            m_windowCameLast = true;
        emit happened(name, data);
    }
}

QString Hyprland::ownShortcuts(bool allowed, const QStringList &keyboards) {
    QString lua;
    for (const QString &name : keyboards)
        lua += "hl.device({ name = " + quoted(name) + ", keybinds = " + (allowed ? "true" : "false") + " }) ";
    return lua;
}

QString Hyprland::focus(const QString &where) {
    static const QString workspace = "workspace:";
    return where.startsWith(workspace) ? toWorkspace(where.mid(workspace.size())) : "hl.dsp.focus({ window = " + quoted("address:" + where) + " })";
}

QString Hyprland::toWorkspace(const QString &which) {
    // The next one on this monitor; without the m it may be on another.
    if (which.startsWith('+') || which.startsWith('-'))
        return "hl.dsp.focus({ workspace = " + quoted("m" + which) + " })";
    // On Omarchy each monitor has its own workspaces 1 to 10, which have other
    // numbers in Hyprland, and this is what its own keys do.
    if (which.toInt() > 10)
        return "hl.dsp.focus({ workspace = " + quoted(which) + " })";
    return QString("o and o.workspaces and o.workspaces.focus and o.workspaces.focus(%1) or hl.dsp.focus({ workspace = %2 })")
        .arg(which.toInt())
        .arg(quoted(which));
}
