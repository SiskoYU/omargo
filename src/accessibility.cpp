#include "accessibility.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QElapsedTimer>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusVariant>
#include <QDeadlineTimer>
#include <QHash>
#include <QLocalSocket>
#include <QMap>
#include <QProcess>
#include <QRegularExpression>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <deque>
#include <optional>
#include <tuple>
#include <vector>

#include <unistd.h>

#include "labels.h"

namespace {

// What a field with a number says. Browsers pass it on in half the precision, and
// 19.99 becomes 19.9899997711182 when that isn't taken into account.
QString digitsOf(double number) {
    if (const float half = float(number); double(half) == number) {
        char digits[64];
        const auto end = std::to_chars(digits, digits + sizeof digits, half, std::chars_format::fixed);
        if (end.ec == std::errc())
            return QString::fromLatin1(digits, end.ptr - digits);
    }
    return QString::number(number, 'g', 15);
}

const QString accessibleInterface = "org.a11y.atspi.Accessible", componentInterface = "org.a11y.atspi.Component",
              textInterface = "org.a11y.atspi.Text", valueInterface = "org.a11y.atspi.Value",
              propertiesInterface = "org.freedesktop.DBus.Properties";

// AT-SPI's own numbers. The names it gives for them differ between toolkits
// (GTK 4 calls a password entry a "text box"), the numbers don't.
enum Role {
    Alert = 2, CheckBox = 7, CheckMenuItem = 8, ColumnHeader = 10, ComboBox = 11, DesktopIcon = 13, Dial = 15, Dialog = 16,
    Frame = 23, Icon = 26, Image = 27, Label = 29, List = 31, ListItem = 32, Menu = 33, MenuBar = 34, MenuItem = 35,
    PageTab = 37, PageTabList = 38, PasswordText = 40, PopupMenu = 41, ProgressBar = 42, Button = 43, RadioButton = 44,
    RadioMenuItem = 45, RowHeader = 47, ScrollBar = 48, ScrollPane = 49, Separator = 50, Slider = 51, SpinButton = 52,
    StatusBar = 54, Table = 55, TableCell = 56, TableColumnHeader = 57, TableRowHeader = 58, TearoffMenuItem = 59,
    Terminal = 60, Text = 61, ToggleButton = 62, Tree = 65, TreeTable = 66, Viewport = 68, WindowRole = 69,
    Paragraph = 73, Application = 75, Autocomplete = 76, EditBar = 77, Entry = 79, Caption = 81, DocumentFrame = 82,
    Heading = 83, Link = 88, TableRow = 90, TreeItem = 91, DocumentSpreadsheet = 92, DocumentPresentation = 93,
    DocumentText = 94, DocumentWeb = 95, DocumentEmail = 96, ListBox = 98, Static = 116, PushButtonMenu = 129,
    Switch = 130,
};

enum State : quint64 {
    Active = 1ull << 1, Checked = 1ull << 4, Defunct = 1ull << 6, Editable = 1ull << 7, Enabled = 1ull << 8,
    Expandable = 1ull << 9, Expanded = 1ull << 10, Focusable = 1ull << 11, Focused = 1ull << 12, MultiLine = 1ull << 17, Pressed = 1ull << 20, Selected = 1ull << 23,
    Sensitive = 1ull << 24, Showing = 1ull << 25, Visible = 1ull << 30, ReadOnly = 1ull << 43,
};

constexpr uint screenCoordinates = 0, windowCoordinates = 1;
// To where the least has to move for it to show.
constexpr uint anywhere = 6;

// How many calls are under way at once. Enough to keep an app busy, and few
// enough that a slow one isn't left with a pile of work nobody waits for. A bus
// may also refuse more than 128 of them.
constexpr int callsAtOnce = 100;
// A container with more children than this is looked at more carefully.
constexpr int manyChildren = 100;
constexpr int mostRows = 400;
constexpr int mostChildren = 2000;
constexpr int mostNodes = 5000;
// And of what a web page has out of view.
constexpr int mostFurther = 600;

// One object in an app's tree: the app's name on the bus, and the object's path.
struct Ref {
    QString bus;
    QString path;

    bool isNull() const { return path.isEmpty() || path == "/org/a11y/atspi/null"; }
    bool operator==(const Ref &other) const { return bus == other.bus && path == other.path; }
};

// What an object can't tell about itself, but the ones around it can.
struct Surroundings {
    QRect clip; // What the scrolling areas around it leave on show.
    bool web = false; // In a web page.
    QPoint error; // How far off the app's own idea of its position is.
    bool sheets = false; // Right in a file of a spreadsheet program.
};

struct Node {
    Ref ref;
    int parent = -1;
    int role = 0;
    quint64 states = 0;
    int children = 0;
    QString name;
    // In the window's own coordinates, as is the clip.
    QRect box;
    Surroundings around;

    QString value;
    QStringList choices;
    bool password = false;
    bool ofMoreLines = false;
    bool dropped = false;
    // Of a list: it has rows below the part that shows. Of a row: it is the last one that does.
    bool goesOn = false, last = false;

    QRect shown() const { return box & around.clip; }
    bool isShowing() const { return (states & Showing) && (states & Visible) && !(states & Defunct); }
    // Part of the page, but scrolled out of view: what a page hides isn't visible either.
    bool isOutOfView() const { return !(states & Showing) && (states & Visible) && !(states & Defunct); }
};

// What an app tells about all its objects in one answer, which is everything but
// where they are. GTK 4 does this; the others have nothing to give.
struct Cached {
    int role = 0;
    quint64 states = 0;
    int children = 0;
    QString name;
    QList<QPair<int, QString>> contents;
};
using Cache = QHash<QString, Cached>;

// Where a window's own coordinates are in the global layout.
struct Placement {
    Ref frame;
    QRect box;
    QSize size;
    QPointF origin;
    qreal scale = 1;
    QString toolkit;

    // GTK 3 calls itself "gtk".
    bool isGtk4() const { return toolkit == "GTK"; }
    QRect clip() const {
        return QRectF(origin, QSizeF(size) * scale).toRect();
    }
    QRect toDesktop(const QRect &rect, const Window &window) const {
        return QRectF((rect.x() - origin.x()) / scale + window.geometry.x(),
                      (rect.y() - origin.y()) / scale + window.geometry.y(), rect.width() / scale, rect.height() / scale).toRect();
    }
    QPoint toWindow(const QPoint &point, const Window &window) const {
        return ((QPointF(point) - window.geometry.topLeft()) * scale + origin).toPoint();
    }
};

// GTK 4 gives a page of a stack or notebook the place of what is on it, and
// then adds that place once more for what is on it. A page and its only child
// are the same size, so one that starts away from the page, and just as far as
// the page starts from the stack, is one that was counted twice.
QPoint pageError(const QRect &box, const QRect &page, const QRect &stack) {
    const QPoint off = box.topLeft() - page.topLeft();
    return box.size() == page.size() && off == page.topLeft() - stack.topLeft() ? off : QPoint();
}

// What a role is to a person: something to read, a row to pick, or a control.
struct Kind {
    enum Type { None, Reading, Row, Control };
    Type type = None;
    QString name;
    // Has nothing inside but its own label.
    bool leaf = false;
};

Kind kindOf(const Node &node) {
    // Millions of cells, one after the other the same thing to the keyboard.
    if (node.role == Table && node.around.sheets)
        return {Kind::Control, "spreadsheet", true};
    static const QHash<int, Kind> kinds{
        {Button, {Kind::Control, "button", true}}, {PushButtonMenu, {Kind::Control, "button", true}},
        {ToggleButton, {Kind::Control, "toggle button", true}}, {Link, {Kind::Control, "link", true}},
        {Text, {Kind::Control, "text field", true}}, {Entry, {Kind::Control, "text field", true}},
        {EditBar, {Kind::Control, "text field", true}}, {Autocomplete, {Kind::Control, "text field", true}},
        {PasswordText, {Kind::Control, "text field", true}}, {Terminal, {Kind::Control, "terminal", true}},
        {CheckBox, {Kind::Control, "checkbox", true}}, {RadioButton, {Kind::Control, "radio button", true}},
        {Switch, {Kind::Control, "switch", true}}, {Slider, {Kind::Control, "slider", true}},
        {Dial, {Kind::Control, "slider", true}}, {SpinButton, {Kind::Control, "number field", true}},
        {ComboBox, {Kind::Control, "dropdown", false}}, {PageTab, {Kind::Control, "tab", false}},
        {MenuItem, {Kind::Control, "menu item", false}}, {CheckMenuItem, {Kind::Control, "menu item", false}},
        {RadioMenuItem, {Kind::Control, "menu item", false}}, {TearoffMenuItem, {Kind::Control, "menu item", false}},
        {Icon, {Kind::Row, "icon", true}}, {DesktopIcon, {Kind::Row, "icon", true}},
        {ListItem, {Kind::Row, "list item", false}}, {TreeItem, {Kind::Row, "tree item", false}},
        {TableRow, {Kind::Row, "row", false}}, {TableCell, {Kind::Row, "cell", false}},
        {ColumnHeader, {Kind::Row, "column header", false}}, {TableColumnHeader, {Kind::Row, "column header", false}},
        {RowHeader, {Kind::Row, "row header", false}}, {TableRowHeader, {Kind::Row, "row header", false}},
        {Heading, {Kind::Reading, "heading", false}}, {Label, {Kind::Reading, "text", false}},
        {Static, {Kind::Reading, "text", true}}, {Paragraph, {Kind::Reading, "text", false}},
        {Caption, {Kind::Reading, "text", false}}, {StatusBar, {Kind::Reading, "text", false}},
        {ProgressBar, {Kind::Reading, "progress bar", true}},
        {ScrollBar, {Kind::None, {}, true}}, {Separator, {Kind::None, {}, true}}, {Image, {Kind::None, {}, true}},
    };
    // What only holds other things, also when it can have the keyboard.
    static const QList<int> holders{Dialog, Frame, List, Menu, MenuBar, PageTabList, ScrollPane, Table, Tree, TreeTable,
                                    Viewport, WindowRole, Application, DocumentFrame, DocumentSpreadsheet,
                                    DocumentPresentation, DocumentText, DocumentWeb, DocumentEmail, ListBox};
    const auto known = kinds.constFind(node.role);
    if (known != kinds.cend())
        return known->name == "text field" && (node.states & MultiLine) ? Kind{Kind::Control, "text area", true} : *known;
    if (holders.contains(node.role))
        return {};
    // A web page can make a text field out of anything, and an app can draw its own controls.
    if ((node.states & Focusable) && (node.states & Editable))
        return {Kind::Control, node.states & MultiLine ? "text area" : "text field", true};
    if ((node.states & Focusable) && !node.name.isEmpty() && node.children == 0)
        return {Kind::Control, "control", true};
    return {};
}

bool isTextField(const Node &node) { return kindOf(node).name.startsWith("text "); }

// Areas that show a part of what is in them. A web page's lists don't scroll by
// themselves, and a menu may well hang out of one.
bool scrolls(const Node &node) {
    switch (node.role) {
    case DocumentWeb: case DocumentFrame:
        return true;
    case ScrollPane: case Viewport: case List: case ListBox: case Table: case Tree: case TreeTable:
        return !node.around.web;
    default:
        return false;
    }
}

bool holdsRows(int role) {
    return role == List || role == ListBox || role == Table || role == Tree || role == TreeTable;
}

// A label as a person reads it: one line, without the invisible characters and
// icon-font glyphs that mean nothing to a reader and could hide a word like
// "Send" from the checks that look for it.
QString clean(const QString &text, int most) {
    QList<uint> kept;
    // Nobody reads on in a label the size of a book.
    const QList<uint> characters = text.left(4 * most + 400).toUcs4();
    for (const uint character : characters) {
        const QChar::Category category = QChar::category(character);
        if (category == QChar::Other_Control)
            kept << ' ';
        else if (category != QChar::Other_Format && category != QChar::Other_PrivateUse
                 && category != QChar::Other_Surrogate && category != QChar::Other_NotAssigned && character != 0xfffc)
            kept << character;
    }
    const QString line = QString::fromUcs4(reinterpret_cast<const char32_t *>(kept.constData()), kept.size()).simplified();
    const QList<uint> letters = line.toUcs4();
    if (letters.size() <= most)
        return line;
    return QString::fromUcs4(reinterpret_cast<const char32_t *>(letters.constData()), most - 1).trimmed() + QChar(0x2026);
}

// GTK 4 names a button with a menu twice over: "Options Options".
QString once(const QString &name) {
    const qsizetype half = name.size() / 2;
    return name.size() % 2 && name[half] == ' ' && name.left(half) == name.mid(half + 1) ? name.left(half) : name;
}

// Many pages hide the checkbox itself and draw their own in its label, which is
// what gets the click then: at its start, since there may be a link further on.
bool isHiddenToggle(const Node &node) {
    return node.around.web && (node.role == CheckBox || node.role == RadioButton) && !node.box.isEmpty() && (node.box.width() <= 2 || node.box.height() <= 2);
}
QRect drawnIn(const QRect &label, const QRect &own) {
    constexpr int size = 24, tallest = 120;
    return label.height() > 2 && label.height() <= tallest && label.width() > 2 ? QRect(label.topLeft(), label.size().boundedTo(QSize(size, size))) : own;
}

constexpr int longestLabel = 80, longestValue = 200;
// Of a field that was filled in: more than ever goes into one, see Tools.
constexpr int longestWhole = 2400;
// While labels are compared, before they are cut to size.
constexpr int longestName = 400;

bool saysSomething(const QString &text) {
    return std::any_of(text.cbegin(), text.cend(), [](QChar letter) { return letter.isLetterOrNumber() || letter.isSurrogate(); });
}

// A label next to a field often has a colon or a star the field's name lacks.
QString bare(QString text) {
    while (!text.isEmpty() && (text.back() == ':' || text.back() == '*' || text.back().isSpace()))
        text.chop(1);
    return text.toCaseFolded();
}

bool namesPassword(const QString &text) {
    static const QRegularExpression words(
        "passw|passphrase|passcode|kennwort|wachtwoord|mot de passe|contrase\\x{f1}a|senha|adgangskode|l\\x{f6}senord|"
        "\\x{43f}\\x{430}\\x{440}\\x{43e}\\x{43b}|\\x{5bc6}\\x{7801}|\\x{30d1}\\x{30b9}\\x{30ef}\\x{30fc}\\x{30c9}|\\bpin\\b",
        QRegularExpression::CaseInsensitiveOption);
    return words.match(text).hasMatch();
}

bool namesPassword(const QMap<QString, QString> &attributes) {
    static const QRegularExpression inCode("passw|passwd|\\bpwd\\b", QRegularExpression::CaseInsensitiveOption);
    for (const QString &value : attributes)
        if (inCode.match(value).hasMatch() || namesPassword(value))
            return true;
    return false;
}

// GTK's entries can hide what is typed without saying they hold a password;
// what they give for it is a row of dots.
bool isMasked(const QString &value) {
    static const QRegularExpression dots("^[\\x{2022}\\x{25cf}\\x{2b24}\\x{2219}\\x{26ab}*]+$");
    return dots.match(value).hasMatch();
}

// An error has arguments too: its text, which is not what was asked for. And
// taking apart anything but what was expected ends the program.
bool holds(const QDBusMessage &reply, const char *signature) {
    return reply.type() == QDBusMessage::ReplyMessage && reply.signature() == signature;
}

QRect boxIn(const QDBusMessage &reply) {
    if (!holds(reply, "(iiii)"))
        return {};
    const auto argument = reply.arguments().constFirst().value<QDBusArgument>();
    int x = 0, y = 0, width = 0, height = 0;
    argument.beginStructure();
    argument >> x >> y >> width >> height;
    argument.endStructure();
    // GTK gives what happens to be in memory for a page that was never shown.
    if (width <= 0 || height <= 0 || width > 100000 || height > 100000 || qAbs(qint64(x)) > 1000000 || qAbs(qint64(y)) > 1000000)
        return {};
    return QRect(x, y, width, height);
}

quint64 oneState(const QDBusArgument &argument) {
    quint64 states = 0;
    argument.beginArray();
    for (int word = 0; !argument.atEnd(); ++word) {
        uint bits = 0;
        argument >> bits;
        if (word < 2)
            states |= quint64(bits) << (32 * word);
    }
    argument.endArray();
    return states;
}

quint64 statesIn(const QDBusMessage &reply) {
    return holds(reply, "au") ? oneState(reply.arguments().constFirst().value<QDBusArgument>()) : 0;
}

Ref oneRef(const QDBusArgument &argument, const QString &sender) {
    Ref ref;
    QDBusObjectPath path;
    argument.beginStructure();
    argument >> ref.bus >> path;
    argument.endStructure();
    ref.path = path.path();
    if (ref.bus.isEmpty())
        ref.bus = sender;
    return ref;
}

Ref refIn(const QDBusMessage &reply, const QString &sender) {
    if (!holds(reply, "(so)"))
        return {};
    return oneRef(reply.arguments().constFirst().value<QDBusArgument>(), sender);
}

QList<Ref> refsIn(const QDBusMessage &reply, const QString &sender) {
    QList<Ref> refs;
    if (!holds(reply, "a(so)"))
        return refs;
    const auto argument = reply.arguments().constFirst().value<QDBusArgument>();
    argument.beginArray();
    while (!argument.atEnd()) {
        const Ref ref = oneRef(argument, sender);
        if (!ref.isNull())
            refs << ref;
    }
    argument.endArray();
    return refs;
}

QVariant propertyIn(const QDBusMessage &reply) {
    return holds(reply, "v") ? reply.arguments().constFirst().value<QDBusVariant>().variant() : QVariant();
}

Ref parentIn(const QVariant &property, const QString &sender) {
    if (!property.canConvert<QDBusArgument>())
        return {};
    const auto argument = property.value<QDBusArgument>();
    return argument.currentSignature() == "(so)" ? oneRef(argument, sender) : Ref();
}

QMap<QString, QString> attributesIn(const QDBusMessage &reply) {
    QMap<QString, QString> attributes;
    if (holds(reply, "a{ss}"))
        reply.arguments().constFirst().value<QDBusArgument>() >> attributes;
    return attributes;
}

int numberIn(const QDBusMessage &reply) { return holds(reply, "u") ? reply.arguments().constFirst().toInt() : 0; }

Cache cacheIn(const QDBusMessage &reply) {
    Cache cache;
    if (!holds(reply, "a((so)(so)(so)iiassusau)"))
        return cache;
    const auto argument = reply.arguments().constFirst().value<QDBusArgument>();
    argument.beginArray();
    while (!argument.atEnd()) {
        argument.beginStructure();
        const Ref ref = oneRef(argument, {});
        oneRef(argument, {}); // Its app.
        const Ref parent = oneRef(argument, {});
        int index = 0, children = 0;
        QStringList interfaces;
        QString name, description;
        uint role = 0;
        argument >> index >> children >> interfaces >> name >> role >> description;
        const quint64 states = oneState(argument);
        argument.endStructure();
        Cached &entry = cache[ref.path];
        entry.role = int(role);
        entry.states = states;
        entry.children = children;
        entry.name = name;
        if (index >= 0)
            cache[parent.path].contents << qMakePair(index, ref.path);
    }
    argument.endArray();
    for (Cached &entry : cache)
        std::sort(entry.contents.begin(), entry.contents.end());
    return cache;
}

bool ranOut(const QDBusMessage &reply) {
    return reply.errorName() == "org.freedesktop.DBus.Error.NoReply" || reply.errorName() == "org.freedesktop.DBus.Error.Timeout"
        || reply.errorName() == "org.freedesktop.DBus.Error.TimedOut";
}

QString newConnectionName() {
    static std::atomic<int> count = 0;
    return QString("omargo-accessibility-%1").arg(++count);
}

// Whether a bus is there and talking. QtDBus waits 25 seconds for one that
// takes the connection and then says nothing, and holds up every other bus the
// app uses meanwhile; so first say hello to it by hand.
bool answers(const QString &address, int budget) {
    static const QRegularExpression socketPath("^unix:(?:[^;]*,)?(path|abstract)=([^,;]+)");
    const auto match = socketPath.match(address);
    if (!match.hasMatch())
        return !address.isEmpty();
    const QDeadlineTimer deadline(budget);
    QLocalSocket socket;
    if (match.captured(1) == "abstract")
        socket.setSocketOptions(QLocalSocket::AbstractNamespaceOption);
    socket.connectToServer(QString::fromUtf8(QByteArray::fromPercentEncoding(match.captured(2).toUtf8())));
    if (!socket.waitForConnected(budget))
        return false;
    socket.write(QByteArray(1, '\0') + "AUTH EXTERNAL " + QByteArray::number(getuid()).toHex() + "\r\n");
    return socket.waitForReadyRead(qMax<int>(1, deadline.remainingTime())) && socket.readAll().startsWith("OK");
}

// Counts repairs, so that every reader tries again right after one.
std::atomic<int> repairs = 0;

// Left to right within a row, rows from the top down. Two things are on the
// same row when their middles are close, whatever their heights.
void sortForReading(QList<Element> &elements) {
    std::sort(elements.begin(), elements.end(), [](const Element &a, const Element &b) {
        return std::make_tuple(a.box.top(), a.box.left()) < std::make_tuple(b.box.top(), b.box.left());
    });
    QList<Element> sorted;
    while (!elements.isEmpty()) {
        const QRect first = elements.constFirst().box;
        QList<Element> row, rest;
        for (const Element &element : std::as_const(elements)) {
            const int apart = qAbs(element.box.center().y() - first.center().y());
            (apart * 2 < qMin(element.box.height(), first.height()) ? row : rest) << element;
        }
        std::stable_sort(row.begin(), row.end(), [](const Element &a, const Element &b) { return a.box.left() < b.box.left(); });
        sorted << row;
        elements = rest;
    }
    elements = sorted;
}

// What is on top at a point, inside one node: a control when there is one, or
// else words.
int topmostAt(const std::vector<Node> &nodes, int top, const QPoint &point) {
    const auto topmost = [&](auto &&self, int index, bool words) -> int {
        for (int i = int(nodes.size()) - 1; i > index; --i) {
            const int found = nodes[i].parent == index ? self(self, i, words) : -1;
            if (found >= 0)
                return found;
        }
        const Kind::Type type = kindOf(nodes[index]).type;
        // A row without a name has a label inside that isn't at this point.
        const bool counts = nodes[index].shown().contains(point)
            && (!nodes[index].dropped || (type == Kind::Row && nodes[index].name.isEmpty()));
        return counts && (type == Kind::Reading) == words ? index : -1;
    };
    const int found = topmost(topmost, top, false);
    return found < 0 ? topmost(topmost, top, true) : found;
}

// The open menu or dialog at a point, which covers what comes later all the
// same, or -1. GTK 4 hangs its menus in the button that opens them.
int floatingAt(const std::vector<Node> &nodes, const QPoint &point) {
    int top = -1;
    for (int i = 1; i < int(nodes.size()); ++i) {
        const Node &node = nodes[i], &holder = nodes[node.parent];
        const bool floats = node.role == PopupMenu || node.role == Dialog || node.role == Alert
            || (node.role == Menu && holder.role != MenuBar) || (kindOf(holder).leaf && !holder.box.contains(node.box));
        if (floats && node.shown().contains(point))
            top = i;
    }
    return top;
}

} // namespace

struct Accessibility::Private {
    QString givenAddress;
    QString connectionName;
    QDBusConnection bus{QString()};
    // Why the bus can't be used, and when to try again.
    QString trouble;
    bool broken = false;
    QDeadlineTimer retry;
    int seenRepairs = 0;

    QDeadlineTimer deadline;
    std::deque<QDBusPendingCall> underWay;
    // An answer that didn't come in time, since the last start().
    bool late = false;
    // There was more than it is worth looking at.
    bool cut = false;
    // What the last walk() passed by in a web page because it is out of view.
    std::vector<Node> passedBy;
    // This walk() is through that, and hides nothing for not showing.
    bool further = false;
    // What a field holds is read to its end, to compare it.
    bool whole = false;
    int most() const { return whole ? longestWhole : longestValue; }

    // Which apps on the bus belong to a process, and where each window's tree
    // starts. Names on a bus are never used twice, so these only go stale by
    // their app going away.
    QHash<qint64, QList<Ref>> apps;
    QHash<QString, Placement> placements;
    // For each element that was given out, by window.
    QHash<QString, QHash<QString, Surroundings>> surroundings;

    void start(int budget) {
        deadline = QDeadlineTimer(budget, Qt::PreciseTimer);
        late = cut = further = whole = false;
        passedBy.clear();
    }
    // QtDBus's timers may be five percent late, so ask for a little less.
    int timeLeft() const { return qMax(1, int(deadline.remainingTime() * 95 / 100)); }

    QDBusPendingCall call(const Ref &ref, const QString &interface, const QString &method, const QVariantList &arguments = {}) {
        while (!underWay.empty() && (underWay.size() >= callsAtOnce || underWay.front().isFinished())) {
            underWay.front().waitForFinished();
            underWay.pop_front();
        }
        QDBusMessage message = QDBusMessage::createMethodCall(ref.bus, ref.path, interface, method);
        message.setArguments(arguments);
        message.setAutoStartService(false);
        underWay.push_back(bus.asyncCall(message, timeLeft()));
        return underWay.back();
    }
    QDBusPendingCall property(const Ref &ref, const QString &interface, const QString &name) {
        return call(ref, propertiesInterface, "Get", {interface, name});
    }
    QDBusMessage answer(QDBusPendingCall call) {
        call.waitForFinished();
        const QDBusMessage reply = call.reply();
        late |= ranOut(reply);
        return reply;
    }

    void hangUp();
    void finish();
    bool connect();
    bool fail(const QString &why, bool isBroken, int retryAfter);
    QString askAddress(bool *slow);

    QList<Ref> appsOf(qint64 pid);
    bool place(const Window &window, Placement *placement);
    bool placeAgain(const Window &window, Placement *placement);
    void measure(const Window &window, Placement *placement);

    std::vector<Node> walk(const std::vector<Node> &tops, const Placement &placement, const Cache &cache = {});
    std::vector<Node> walk(const Ref &top, const Surroundings &around, const Placement &placement, const Cache &cache = {}) {
        Node first;
        first.ref = top;
        first.around = around;
        return walk(std::vector<Node>{first}, placement, cache);
    }
    QList<Element> beyond(const Placement &placement, const Window &window, const Cache &cache, int most, bool *more);
    Cache cacheOf(const Placement &placement);
    QList<Ref> rowsOnShow(const Node &list);
    std::vector<Node> onShow(const Window &window, Placement *placement, Cache *cache);
    QList<Node *> worthTelling(std::vector<Node> &nodes, const Placement &placement, bool stopped);
    void tellWhereListsGoOn(const std::vector<Node> &nodes, const QList<Node *> &kept);
    void addPadding(std::vector<Node> &nodes);
    void nameByContents(std::vector<Node> &nodes);
    void dropRepeats(std::vector<Node> &nodes);
    void describe(const QList<Node *> &nodes);
    void readChoices(const QList<Node *> &nodes);
    Element elementOf(const Node &node, const Placement &placement, const Window &window) const;
    Element look(const Ref &ref, const Placement &placement, const Window &window);
    Ref hitTest(const QPoint &point, const Placement &placement);
    Ref holderOf(const Ref &hit, const Placement &placement);
    void placeHiddenToggles(std::vector<Node> &nodes);
    enum Top { Itself, Around, SomethingElse };
    Top onTop(const Ref &ref, const QRect &box, const Placement &placement, Ref *other = nullptr);
    void toTheMiddle(const Ref &ref, const Placement &placement, const Window &window, QPoint *place = nullptr);
    Ref search(const QPoint &point, const Placement &placement, const Window &window);
    std::vector<Node> spread(const Ref &top, const QRect &area, const Placement &placement);
    std::optional<Element> inMenu(std::vector<Node> &nodes, const QPoint &point, const Placement &placement, const Window &window);
};

void Accessibility::Private::hangUp() {
    underWay.clear();
    apps.clear();
    bus = QDBusConnection(QString());
    if (!connectionName.isEmpty())
        QDBusConnection::disconnectFromBus(connectionName);
    connectionName.clear();
}

// The bus keeps count of questions that were never answered, and at some point
// takes no more. A new connection, which is quick to make, starts at none.
void Accessibility::Private::finish() {
    if (late)
        hangUp();
}

bool Accessibility::Private::fail(const QString &why, bool isBroken, int retryAfter) {
    trouble = why;
    broken = isBroken;
    retry = QDeadlineTimer(retryAfter);
    return false;
}

void Accessibility::announce() {
    QDBusMessage message = QDBusMessage::createMethodCall("org.a11y.Bus", "/org/a11y/bus", propertiesInterface, "Set");
    message.setArguments({"org.a11y.Status", "IsEnabled", QVariant::fromValue(QDBusVariant(true))});
    QDBusConnection::sessionBus().asyncCall(message);
}

// Asks the session bus where the accessibility bus is, and switches
// accessibility on while there. Qt apps stay off the accessibility bus until
// that is on, and join it at once when it changes; GTK's are always there.
QString Accessibility::Private::askAddress(bool *slow) {
    const QString name = newConnectionName();
    QString address;
    {
        const QDBusConnection session = QDBusConnection::connectToBus(QDBusConnection::SessionBus, name);
        auto ask = [&](const QString &interface, const QString &method, const QVariantList &arguments) {
            QDBusMessage message = QDBusMessage::createMethodCall("org.a11y.Bus", "/org/a11y/bus", interface, method);
            message.setArguments(arguments);
            return session.asyncCall(message, timeLeft());
        };
        if (session.isConnected()) {
            const QDBusPendingCall where = ask("org.a11y.Bus", "GetAddress", {});
            const QDBusPendingCall enabled = ask(propertiesInterface, "Get", {"org.a11y.Status", "IsEnabled"});
            const QDBusMessage reply = answer(where);
            *slow = ranOut(reply);
            if (holds(reply, "s"))
                address = reply.arguments().constFirst().toString();
            const QVariant on = propertyIn(answer(enabled));
            if (on.typeId() == QMetaType::Bool && !on.toBool())
                answer(ask(propertiesInterface, "Set",
                           {"org.a11y.Status", "IsEnabled", QVariant::fromValue(QDBusVariant(true))}));
        }
    }
    QDBusConnection::disconnectFromBus(name);
    return address;
}

bool Accessibility::Private::connect() {
    const bool repaired = seenRepairs != repairs;
    if (repaired) {
        seenRepairs = repairs;
        retry = QDeadlineTimer(0);
    } else if (bus.isConnected()) {
        return true;
    } else if (!trouble.isEmpty() && !retry.hasExpired()) {
        return false;
    }
    // The bus that these were on is gone, and a new one uses the names again.
    if (repaired || !connectionName.isEmpty()) {
        placements.clear();
        surroundings.clear();
    }
    hangUp();
    const QString unreachable = tr("Omargo can't reach the part of your desktop that tells buttons and text apart, so it "
                                   "goes by the picture alone. Repairing it may help.");
    bool slow = false;
    const QString address = givenAddress.isEmpty() ? askAddress(&slow) : givenAddress;
    if (slow)
        return fail(tr("Your desktop was still getting ready to tell buttons and text apart. Omargo tries again in a moment."),
                    false, 1000);
    if (!answers(address, timeLeft()))
        return fail(unreachable, true, 10000);
    connectionName = newConnectionName();
    bus = QDBusConnection::connectToBus(address, connectionName);
    if (!bus.isConnected()) {
        hangUp();
        return fail(unreachable, true, 10000);
    }
    trouble.clear();
    broken = false;
    return true;
}

QList<Ref> Accessibility::Private::appsOf(qint64 pid) {
    const auto known = apps.constFind(pid);
    if (known != apps.cend())
        return *known;
    // The registry starts by itself, unlike an app.
    QDBusMessage message = QDBusMessage::createMethodCall("org.a11y.atspi.Registry", "/org/a11y/atspi/accessible/root",
                                                          accessibleInterface, "GetChildren");
    const QList<Ref> roots = refsIn(answer(bus.asyncCall(message, timeLeft())), "org.a11y.atspi.Registry");
    std::vector<QDBusPendingCall> owners;
    owners.reserve(roots.size());
    for (const Ref &root : roots)
        owners.push_back(call({"org.freedesktop.DBus", "/org/freedesktop/DBus"}, "org.freedesktop.DBus",
                              "GetConnectionUnixProcessID", {root.bus}));
    apps.clear();
    for (qsizetype i = 0; i < roots.size(); ++i) {
        const QDBusMessage reply = answer(owners[i]);
        if (holds(reply, "u"))
            apps[reply.arguments().constFirst().toUInt()] << roots[i];
    }
    return apps.value(pid);
}

// Finds the tree of a window: of its app's windows, the one with its title,
// size and focus. Without a likeness there is none: boxes from another window
// would send a click somewhere else.
bool Accessibility::Private::place(const Window &window, Placement *placement) {
    if (window.pid <= 0 || window.geometry.isEmpty())
        return false;
    const bool wasKnown = apps.contains(window.pid);
    int best = 0;
    for (const bool again : {false, true}) {
        if (again) {
            // The app may have started over, or come late.
            if (best || !wasKnown || late)
                break;
            apps.remove(window.pid);
        }
        struct Question {
            Ref ref;
            // Which of the roots it is under.
            qsizetype root;
            QDBusPendingCall name, states, box;
        };
        std::vector<QDBusPendingCall> openings, toolkits;
        const QList<Ref> roots = appsOf(window.pid);
        for (const Ref &root : roots) {
            openings.push_back(call(root, accessibleInterface, "GetChildren"));
            toolkits.push_back(property(root, "org.a11y.atspi.Application", "ToolkitName"));
        }
        std::vector<Question> questions;
        for (qsizetype i = 0; i < roots.size(); ++i)
            for (const Ref &ref : refsIn(answer(openings[i]), roots[i].bus))
                if (questions.size() < 64)
                    questions.push_back({ref, i, property(ref, accessibleInterface, "Name"), call(ref, accessibleInterface, "GetState"),
                                         call(ref, componentInterface, "GetExtents", {windowCoordinates})});
        // One process can be on the bus twice, each time with a toolkit of its own.
        qsizetype under = -1;
        for (const Question &question : questions) {
            const QString name = clean(propertyIn(answer(question.name)).toString(), longestName);
            const quint64 states = statesIn(answer(question.states));
            const QRect box = boxIn(answer(question.box));
            const QSize off = (box.size() - window.geometry.size());
            int likeness = 0;
            if (!name.isEmpty() && name == clean(window.title, longestName))
                likeness += 4;
            if (qAbs(off.width()) <= 2 && qAbs(off.height()) <= 2)
                likeness += 3;
            if (likeness && bool(states & Active) == window.focused)
                likeness += 2;
            if (likeness > best && !box.isEmpty()) {
                best = likeness;
                under = question.root;
                placement->frame = question.ref;
                placement->box = box;
            }
        }
        if (under >= 0)
            placement->toolkit = propertyIn(answer(toolkits[under])).toString();
    }
    if (!best)
        return false;
    measure(window, placement);
    placements[window.address] = *placement;
    return true;
}

// The compositor knows a window without its shadow; some toolkits count the
// shadow in, and some count in the monitor's own pixels.
void Accessibility::Private::measure(const Window &window, Placement *placement) {
    const QSize size = window.geometry.size();
    const QRect box = placement->box;
    placement->size = size;
    placement->origin = box.topLeft();
    placement->scale = 1;
    const int wider = box.width() - size.width(), taller = box.height() - size.height();
    if (wider <= 2 || taller <= 2)
        return;
    // What is in the frame fills the window without the shadow.
    QRect inside;
    std::vector<QDBusPendingCall> boxes;
    for (const Ref &ref : refsIn(answer(call(placement->frame, accessibleInterface, "GetChildren")), placement->frame.bus).mid(0, 32))
        boxes.push_back(call(ref, componentInterface, "GetExtents", {windowCoordinates}));
    for (const QDBusPendingCall &asked : boxes)
        inside |= boxIn(answer(asked));
    if (qAbs(inside.width() - size.width()) <= 2 && qAbs(inside.height() - size.height()) <= 2) {
        placement->origin = inside.topLeft();
        return;
    }
    // An app that knows no fractions draws at the next whole number.
    for (const qreal scale : {window.scale, std::ceil(window.scale)}) {
        // Rounded on both sides, so never exactly that size.
        if (qAbs(box.width() - size.width() * scale) <= 2 * scale && qAbs(box.height() - size.height() * scale) <= 2 * scale) {
            placement->scale = scale;
            return;
        }
    }
    placement->origin += QPointF(wider / 2.0, taller / 2.0);
}

// The same, for a window that was read before: one question instead of a search.
bool Accessibility::Private::placeAgain(const Window &window, Placement *placement) {
    const auto known = placements.constFind(window.address);
    if (known != placements.cend() && known->size == window.geometry.size()
        && boxIn(answer(call(known->frame, componentInterface, "GetExtents", {windowCoordinates}))) == known->box) {
        *placement = *known;
        return true;
    }
    return !late && place(window, placement);
}

Cache Accessibility::Private::cacheOf(const Placement &placement) {
    return cacheIn(answer(call({placement.frame.bus, "/org/a11y/atspi/cache"}, "org.a11y.atspi.Cache", "GetItems")));
}

// Everything on show from one object down, parents before their children.
// Questions go out as soon as there is something to ask, without waiting for
// the answers to earlier ones: asked one by one, a window takes many times as
// long. And each is work for the app too, so nothing is asked that isn't needed.
std::vector<Node> Accessibility::Private::walk(const std::vector<Node> &tops, const Placement &placement, const Cache &cache) {
    struct Asked {
        Node node;
        // Where it is in the list, once it is known to be on show.
        int index = -1;
        bool boxOnly = false;
        std::optional<QDBusPendingCall> box, role, states, name, count, children;

        int calls() const {
            return box.has_value() + role.has_value() + states.has_value() + name.has_value() + count.has_value()
                + children.has_value();
        }
    };
    std::vector<Node> nodes;
    std::deque<Asked> asked;
    std::deque<QPair<Node, bool>> todo;
    // Another program can draw a part of the window, a web page for one, and its
    // paths may be the same as the app's own.
    const auto cached = [&](const Ref &ref) { return ref.bus == placement.frame.bus ? cache.constFind(ref.path) : cache.cend(); };
    // What was asked here; the rest waits, so that a slow app is noticed in time.
    int waiting = 0;
    auto send = [&](Asked &&question) {
        waiting += question.calls();
        asked.push_back(std::move(question));
    };
    // What is inside a node, now that it is known.
    auto enter = [&](int index, const QList<Ref> &children) {
        const Node &node = nodes[index];
        Node child;
        child.parent = index;
        child.around = node.around;
        child.around.web |= node.role == DocumentWeb;
        child.around.sheets = node.role == DocumentSpreadsheet;
        if (scrolls(node) && !node.box.isEmpty())
            child.around.clip = node.shown();
        cut |= children.size() > mostChildren;
        for (const Ref &ref : children.mid(0, mostChildren)) {
            child.ref = ref;
            todo.push_back({child, children.size() > manyChildren && !holdsRows(node.role)});
        }
    };
    auto open = [&](int index) {
        const Node &node = nodes[index];
        if (node.children > manyChildren && holdsRows(node.role)) {
            enter(index, rowsOnShow(node));
            return;
        }
        const auto known = cached(node.ref);
        if (known != cache.cend() && known->contents.size() == known->children) {
            QList<Ref> children;
            for (const auto &[position, path] : known->contents)
                children << Ref{node.ref.bus, path};
            enter(index, children);
            return;
        }
        Asked next;
        next.index = index;
        next.children = call(node.ref, accessibleInterface, "GetChildren");
        send(std::move(next));
    };

    const auto keepForLater = [&](const Node &node) {
        if (!further && node.around.web && int(passedBy.size()) < (node.box.isEmpty() ? mostRows : mostChildren))
            passedBy.push_back(node);
    };
    const auto passBy = [&](const Node &node) {
        if (node.isShowing() || (further && node.isOutOfView()))
            return false;
        if (node.isOutOfView())
            keepForLater(node);
        return true;
    };

    // A row that is there, but below the part of its list that shows.
    const auto noteBelow = [&](const Node &node) {
        if (node.parent < 0 || node.box.isEmpty() || !(node.states & Visible))
            return;
        Node &list = nodes[node.parent];
        list.goesOn |= holdsRows(list.role) && scrolls(list) && !node.around.clip.isEmpty() && node.box.top() > node.around.clip.bottom();
    };

    for (const Node &top : tops)
        todo.push_back({top, false});

    const size_t most = further ? mostFurther : mostNodes;
    while (nodes.size() < most) {
        while (!todo.empty() && waiting < callsAtOnce) {
            Asked next;
            std::tie(next.node, next.boxOnly) = todo.front();
            todo.pop_front();
            Node &node = next.node;
            const auto known = cached(node.ref);
            if (known != cache.cend()) {
                node.role = known->role;
                node.states = known->states;
                if (passBy(node))
                    continue;
            } else if (!next.boxOnly) {
                next.role = call(node.ref, accessibleInterface, "GetRole");
                next.states = call(node.ref, accessibleInterface, "GetState");
            }
            if (node.box.isEmpty())
                next.box = call(node.ref, componentInterface, "GetExtents", {windowCoordinates});
            send(std::move(next));
        }
        if (asked.empty())
            break;
        const Asked current = std::move(asked.front());
        asked.pop_front();
        waiting -= current.calls();
        const auto reply = [&](const std::optional<QDBusPendingCall> &pending) { return pending ? answer(*pending) : QDBusMessage(); };
        const QDBusMessage box = reply(current.box), role = reply(current.role), states = reply(current.states),
                           name = reply(current.name), count = reply(current.count), children = reply(current.children);
        if (late)
            break;

        if (current.index >= 0) {
            Node &node = nodes[current.index];
            if (current.name)
                node.name = clean(propertyIn(name).toString(), longestName);
            if (current.count) {
                node.children = propertyIn(count).toInt();
                if (node.children > 0)
                    open(current.index);
            }
            if (current.children) {
                const QList<Ref> refs = refsIn(children, node.ref.bus);
                node.children = int(refs.size());
                enter(current.index, refs);
            }
            continue;
        }

        Node node = current.node;
        if (current.box) {
            node.box = boxIn(box);
            if (placement.isGtk4() && node.parent >= 0 && nodes[node.parent].parent >= 0) {
                const Node &page = nodes[node.parent], &stack = nodes[page.parent];
                node.around.error += pageError(node.box, page.box.translated(page.around.error), stack.box.translated(stack.around.error));
            }
            node.box.translate(-node.around.error);
        }
        const bool outside = !node.box.isEmpty() && node.shown().isEmpty();
        const auto known = cached(node.ref);
        if (known == cache.cend()) {
            if (current.boxOnly) {
                if (outside)
                    keepForLater(node);
                else
                    todo.push_back({node, false});
                continue;
            }
            node.role = numberIn(role);
            node.states = statesIn(states);
            noteBelow(node);
            if (passBy(node))
                continue;
        } else {
            noteBelow(node);
            node.name = clean(known->name, longestName);
            node.children = known->children;
        }
        // A menu hangs outside the button it belongs to.
        if (outside && !(node.states & Expanded))
            continue;
        const int index = int(nodes.size());
        nodes.push_back(node);
        const Kind kind = kindOf(node);
        // A button's children are its label, unless a menu hangs from it; what
        // is in a text field is its value, which is asked for on its own terms.
        const bool closed = isTextField(node) || (kind.leaf && !(node.states & Expanded));
        if (known != cache.cend()) {
            if (!closed && node.children > 0)
                open(index);
            continue;
        }
        Asked next;
        next.index = index;
        if (kind.type != Kind::None || (node.states & Focusable) || node.role == Image || node.role == Menu)
            next.name = property(node.ref, accessibleInterface, "Name");
        // How long a list is has to be known before asking for what is in it.
        if (!closed && holdsRows(node.role))
            next.count = property(node.ref, accessibleInterface, "ChildCount");
        else if (!closed)
            next.children = call(node.ref, accessibleInterface, "GetChildren");
        if (next.calls())
            send(std::move(next));
    }
    cut |= nodes.size() >= most;
    return nodes;
}

// The rows of a long list that are on show. A table of a million cells makes
// each one up when it is asked for, so asking for all of them would freeze its
// app. Rows are in order from the top down, which is enough to search by.
QList<Ref> Accessibility::Private::rowsOnShow(const Node &list) {
    constexpr int samples = 16;
    const QRect clip = list.shown();
    auto at = [&](int index) { return call(list.ref, accessibleInterface, "GetChildAtIndex", {index}); };
    // The first row that ends below the top edge, and the first that starts below the bottom one.
    int before = -1, from = list.children, last = -1, to = list.children;
    for (int round = 0; round < 8 && (from - before > samples || to - last > samples); ++round) {
        QList<int> indexes;
        std::vector<QDBusPendingCall> children, boxes;
        for (int i = 1; i <= samples; ++i)
            indexes << before + int(qint64(from - before) * i / (samples + 1)) << last + int(qint64(to - last) * i / (samples + 1));
        std::sort(indexes.begin(), indexes.end());
        indexes.erase(std::unique(indexes.begin(), indexes.end()), indexes.end());
        indexes.removeIf([&](int index) { return index < 0 || index >= list.children; });
        for (const int index : std::as_const(indexes))
            children.push_back(at(index));
        for (const QDBusPendingCall &child : children)
            boxes.push_back(call(refIn(answer(child), list.ref.bus), componentInterface, "GetExtents", {windowCoordinates}));
        bool narrowed = false;
        for (qsizetype i = 0; i < indexes.size(); ++i) {
            const QRect box = boxIn(answer(boxes[i]));
            if (box.isEmpty())
                continue;
            const int index = indexes[i];
            if (box.bottom() < clip.top() ? index > before : index < from) {
                (box.bottom() < clip.top() ? before : from) = index;
                narrowed = true;
            }
            if (box.top() <= clip.bottom() ? index > last : index < to) {
                (box.top() <= clip.bottom() ? last : to) = index;
                narrowed = true;
            }
        }
        if (!narrowed || late)
            break;
    }
    // Rows without boxes can't be searched; the first ones are the best guess.
    const int start = before < 0 && from == list.children ? 0 : qMax(0, before);
    const int end = qMin(qMin(to + 1, list.children), start + mostRows);
    std::vector<QDBusPendingCall> children;
    // A table counts its column headers as its first children, and they stay put.
    for (int index = 0; index < qMin(start, samples); ++index)
        children.push_back(at(index));
    for (int index = start; index < end; ++index)
        children.push_back(at(index));
    QList<Ref> rows;
    for (const QDBusPendingCall &child : children) {
        const Ref ref = refIn(answer(child), list.ref.bus);
        if (!ref.isNull())
            rows << ref;
    }
    return rows;
}

// GTK 4 measures where something is from the inside of what it is in, and where
// that is from its outside. The padding and the border in between are in none of
// its answers, and add up on the way down: a button in a toolbar in a sidebar is
// soon as far off as it is high. What shows is the room left over around what is
// in it, and that is the same on both sides unless there is no telling; a guess
// of half is at worst half as wrong as none.
void Accessibility::Private::addPadding(std::vector<Node> &nodes) {
    // The parts of a dialog that are as wide as it is have more room around them.
    const auto mostIn = [&](const QRect &outer) {
        return (nodes[0].role == Dialog || nodes[0].role == Alert) && outer.width() == nodes[0].box.width() ? 64 : 32;
    };
    std::vector<QRect> contents(nodes.size());
    for (const Node &node : nodes)
        if (node.parent >= 0 && !kindOf(nodes[node.parent]).leaf)
            contents[node.parent] |= node.box.translated(-nodes[node.parent].box.topLeft());
    const auto paddingOf = [&](int index) {
        const QRect outer = nodes[index].box, inner = contents[index];
        // The window itself is measured() already.
        if (index == 0 || outer.isEmpty() || inner.isEmpty())
            return QPoint();
        const int most = mostIn(outer);
        const int wide = outer.width() - inner.width() - 2 * inner.x(), high = outer.height() - inner.height() - 2 * inner.y();
        // Rows start at the top, however much room there is below them.
        const bool wideFits = wide >= 0 && wide <= most, highFits = high >= 0 && high <= most && !holdsRows(nodes[index].role);
        // What fills only one way says about the other as well.
        const int x = wideFits ? wide / 2 : highFits ? high / 2 : 0;
        return QPoint(x, highFits ? high / 2 : x);
    };
    std::vector<QPoint> shift(nodes.size());
    for (int i = 1; i < int(nodes.size()); ++i) {
        Node &node = nodes[i];
        const Node &holder = nodes[node.parent];
        shift[i] = shift[node.parent] + paddingOf(node.parent);
        node.box.translate(shift[i]);
        node.around.error -= shift[i];
        node.around.clip = scrolls(holder) && !holder.box.isEmpty() ? holder.shown() : holder.around.clip;
    }
}

// Rows in GTK 4 have no name of their own, only a label inside.
void Accessibility::Private::nameByContents(std::vector<Node> &nodes) {
    QHash<int, QList<int>> contents;
    for (int i = 0; i < int(nodes.size()); ++i) {
        const bool words = kindOf(nodes[i]).type == Kind::Reading || nodes[i].role == Image;
        if (!words || nodes[i].name.isEmpty())
            continue;
        for (int up = nodes[i].parent; up >= 0; up = nodes[up].parent) {
            const Kind::Type type = kindOf(nodes[up]).type;
            // A heading or paragraph with words of its own has said it already.
            if (type == Kind::Reading && !nodes[up].name.isEmpty())
                break;
            if (type == Kind::Row || type == Kind::Control) {
                if (nodes[up].name.isEmpty())
                    contents[up] << i;
                break;
            }
        }
    }
    for (auto it = contents.begin(); it != contents.end(); ++it) {
        std::stable_sort(it->begin(), it->end(), [&](int a, int b) {
            const QRect &one = nodes[a].box, &other = nodes[b].box;
            return one.bottom() < other.top() || (one.top() <= other.bottom() && one.left() < other.left());
        });
        QStringList words;
        for (const int i : std::as_const(*it))
            words << nodes[i].name;
        nodes[it.key()].name = clean(words.join(' '), longestName);
    }
}

void Accessibility::Private::placeHiddenToggles(std::vector<Node> &nodes) {
    constexpr int most = 60;
    struct Question {
        Node *node;
        QDBusPendingCall role, box;
    };
    std::vector<Question> questions;
    for (Node &node : nodes) {
        if (!isHiddenToggle(node) || questions.size() >= most || late)
            continue;
        if (node.parent >= 0) {
            if (nodes[node.parent].role == Label)
                node.box = drawnIn(nodes[node.parent].box, node.box);
            continue;
        }
        const Ref label = parentIn(propertyIn(answer(property(node.ref, accessibleInterface, "Parent"))), node.ref.bus);
        if (!label.isNull())
            questions.push_back({&node, call(label, accessibleInterface, "GetRole"), call(label, componentInterface, "GetExtents", {windowCoordinates})});
    }
    for (const Question &question : questions) {
        const int role = numberIn(answer(question.role));
        const QRect box = boxIn(answer(question.box));
        if (!late && role == Label)
            question.node->box = drawnIn(box, question.node->box);
    }
}

void Accessibility::Private::dropRepeats(std::vector<Node> &nodes) {
    std::vector<Kind> kinds;
    for (Node &node : nodes) {
        kinds.push_back(kindOf(node));
        const Kind &kind = kinds.back();
        node.dropped = kind.type == Kind::None || node.shown().isEmpty()
            || (kind.type == Kind::Row && node.name.isEmpty())
            || (kind.type == Kind::Reading && node.role != ProgressBar && !saysSomething(node.name));
    }
    // A menu's title is only something to press while it sits in a bar or another menu.
    for (Node &node : nodes)
        if (node.role == Menu && node.parent >= 0 && !node.name.isEmpty())
            node.dropped = nodes[node.parent].role != MenuBar && nodes[node.parent].role != Menu;

    for (int i = 0; i < int(nodes.size()); ++i) {
        Node &node = nodes[i];
        if (node.dropped)
            continue;
        for (int up = node.parent; up >= 0 && !node.dropped; up = nodes[up].parent) {
            Node &holder = nodes[up];
            if (holder.dropped)
                continue;
            const bool same = bare(holder.name) == bare(node.name);
            if (kinds[i].type == Kind::Reading) {
                node.dropped = holder.name.contains(node.name, Qt::CaseInsensitive);
            } else if (kinds[up].type != Kind::Control) {
                // The link in a cell or a heading is what to press, and the row is its cells.
                holder.dropped = same || (holder.role == TableRow && kinds[i].type == Kind::Row);
            } else if (same) {
                // A dropdown is often made of a button.
                node.dropped = node.box.adjusted(-8, -8, 8, 8).contains(holder.box);
            }
        }
    }
    // The label beside a field, which the field already goes by.
    QMultiHash<QString, QRect> controls;
    for (int i = 0; i < int(nodes.size()); ++i)
        if (!nodes[i].dropped && kinds[i].type == Kind::Control && !nodes[i].name.isEmpty())
            controls.insert(bare(nodes[i].name), nodes[i].box);
    for (int i = 0; i < int(nodes.size()); ++i) {
        if (nodes[i].dropped || kinds[i].name != "text")
            continue;
        const auto [begin, end] = controls.equal_range(bare(nodes[i].name));
        nodes[i].dropped = std::any_of(begin, end, [&](const QRect &box) {
            return box.adjusted(-300, -40, 300, 40).intersects(nodes[i].box);
        });
    }
}

// What a closed dropdown has to pick from, and which of those is picked. Browsers
// and Qt tell; GTK makes its list up when it opens.
void Accessibility::Private::readChoices(const QList<Node *> &nodes) {
    constexpr int mostDropdowns = 16, mostChoices = 60;
    struct Question {
        Node *node;
        QDBusPendingCall children;
        std::vector<QDBusPendingCall> names, states;
    };
    std::vector<Question> questions;
    for (Node *node : nodes)
        if (node->role == ComboBox && !(node->states & (Editable | Expanded)) && questions.size() < mostDropdowns)
            questions.push_back({node, call(node->ref, accessibleInterface, "GetChildren"), {}, {}});
    // The list hangs in the dropdown, and what is in it in the list.
    QList<QList<Ref>> inside;
    for (const Question &question : questions)
        inside << refsIn(answer(question.children), question.node->ref.bus);
    for (qsizetype i = 0; i < inside.size(); ++i)
        if (inside[i].size() == 1)
            questions[i].children = call(inside[i].constFirst(), accessibleInterface, "GetChildren");
    for (qsizetype i = 0; i < inside.size(); ++i) {
        const QList<Ref> refs = inside[i].size() == 1 ? refsIn(answer(questions[i].children), inside[i].constFirst().bus) : inside[i];
        for (const Ref &ref : refs.mid(0, mostChoices)) {
            questions[i].names.push_back(property(ref, accessibleInterface, "Name"));
            questions[i].states.push_back(call(ref, accessibleInterface, "GetState"));
        }
    }
    for (Question &question : questions) {
        for (size_t i = 0; i < question.names.size(); ++i) {
            const QString name = clean(propertyIn(answer(question.names[i])).toString(), longestLabel);
            if (name.isEmpty())
                continue;
            question.node->choices << name;
            if (question.node->value.isEmpty() && (statesIn(answer(question.states[i])) & Selected))
                question.node->value = name;
        }
    }
}

// What a field holds, and what an unnamed control says about itself. A
// password is never asked for, so it can't get anywhere either.
void Accessibility::Private::describe(const QList<Node *> &nodes) {
    struct Question {
        Node *node;
        std::vector<QDBusPendingCall> attributes, description, number, text;
    };
    std::vector<Question> questions;
    for (Node *node : nodes) {
        Question question{node, {}, {}, {}, {}};
        const bool range = node->role == Slider || node->role == Dial || node->role == SpinButton || node->role == ProgressBar;
        node->password = node->role == PasswordText;
        if (isTextField(*node) || node->role == ComboBox)
            question.attributes.push_back(call(node->ref, accessibleInterface, "GetAttributes"));
        if (range)
            question.number.push_back(property(node->ref, valueInterface, "CurrentValue"));
        if (node->name.isEmpty())
            question.description.push_back(property(node->ref, accessibleInterface, "Description"));
        if (!question.attributes.empty() || !question.number.empty() || !question.description.empty())
            questions.push_back(std::move(question));
    }
    for (Question &question : questions) {
        Node &node = *question.node;
        if (!question.description.empty())
            node.name = clean(propertyIn(answer(question.description.front())).toString(), longestName);
        if (!question.number.empty()) {
            const QVariant number = propertyIn(answer(question.number.front()));
            if (number.typeId() == QMetaType::Double)
                node.value = node.role == SpinButton ? digitsOf(number.toDouble()) : QString::number(number.toDouble());
        }
        if (question.attributes.empty())
            continue;
        const QDBusMessage reply = answer(question.attributes.front());
        const QMap<QString, QString> attributes = attributesIn(reply);
        if (node.name.isEmpty())
            node.name = clean(attributes.value("placeholder-text", attributes.value("placeholder")), longestName);
        if (node.role == ComboBox)
            node.value = clean(attributes.value("valuetext"), most());
        node.password = node.password || namesPassword(attributes) || namesPassword(node.name)
            || (Labels::saysPassword(node.name) && !Labels::saysSearch(node.name));
        // Without its attributes nobody knows whether this may be read, unless
        // the app has none for anything.
        // QtDBus says that of a Qt app with the name of another error.
        static const QStringList unknown{"org.freedesktop.DBus.Error.UnknownMethod", "org.freedesktop.DBus.Error.UnknownInterface",
                                         "org.freedesktop.DBus.Error.UnknownObject"};
        const bool told = holds(reply, "a{ss}") || unknown.contains(reply.errorName());
        if (!node.password && node.value.isEmpty() && told)
            question.text.push_back(call(node.ref, textInterface, "GetText", {0, most() + 1}));
    }
    for (const Question &question : questions) {
        if (question.text.empty())
            continue;
        const QDBusMessage reply = answer(question.text.front());
        if (!holds(reply, "s"))
            continue;
        const QString whole = reply.arguments().constFirst().toString(), value = clean(whole, most());
        static const QRegularExpression lineEnd(QStringLiteral("[\\n\\r\\x{2028}\\x{2029}]"));
        if (whole.trimmed().contains(lineEnd))
            question.node->ofMoreLines = true;
        if (isMasked(value))
            question.node->password = true;
        else
            question.node->value = value;
    }
    // Qt shows what is picked in a text inside the dropdown, which itself has nothing to say.
    std::vector<std::pair<Node *, QDBusPendingCall>> inside, words;
    for (Node *node : nodes)
        if (node->role == ComboBox && node->value.isEmpty() && !node->password && node->children > 0)
            inside.push_back({node, call(node->ref, accessibleInterface, "GetChildAtIndex", {0})});
    for (const auto &[node, asked] : inside)
        if (const Ref text = refIn(answer(asked), node->ref.bus); !text.isNull())
            words.push_back({node, call(text, textInterface, "GetText", {0, most() + 1})});
    for (const auto &[node, asked] : words)
        if (const QDBusMessage reply = answer(asked); holds(reply, "s"))
            node->value = clean(reply.arguments().constFirst().toString(), most());
    readChoices(nodes);
}

Element Accessibility::Private::elementOf(const Node &node, const Placement &placement, const Window &window) const {
    const Kind kind = kindOf(node);
    const bool twice = placement.isGtk4() && node.role == Button && (node.states & Expandable);
    Element element;
    element.role = node.role == Menu ? QString("menu") : kind.name;
    element.name = clean(twice ? once(node.name) : node.name, longestLabel);
    element.box = placement.toDesktop(node.shown(), window) & window.geometry;
    element.enabled = node.states & (Enabled | Sensitive);
    element.focused = node.states & Focused;
    element.password = node.password;
    if (!node.password && (whole || node.value != node.name))
        element.value = node.value;
    element.choices = node.choices;
    element.editable = (node.states & Editable) || kind.name == "spreadsheet" || (isTextField(node) && !(node.states & ReadOnly));
    element.namedByValue = !node.password && !node.value.isEmpty() && node.value == node.name && (element.editable || node.role == ComboBox);
    element.lastOnShow = node.last;
    element.ofMoreLines = !node.password && (node.ofMoreLines || (node.states & MultiLine));
    // The tab or row that is picked is as good as ticked.
    element.checked = node.states & (Checked | Pressed)
        || ((kind.type == Kind::Row || node.role == PageTab) && (node.states & Selected));
    element.bus = node.ref.bus;
    element.path = node.ref.path;
    return element;
}

// What the last walk() passed by, for as far as that is worth telling: someone
// who fills in a form or reads a page would scroll down to it next.
QList<Element> Accessibility::Private::beyond(const Placement &placement, const Window &window, const Cache &cache, int most, bool *more) {
    // Each word of it is one more to read for the AI.
    constexpr int mostLetters = 4000, longestText = 300;
    constexpr size_t atOnce = 16;
    further = true;
    const QRect clip = placement.clip();
    std::vector<Node> tops = std::exchange(passedBy, {});
    const auto distance = [&](const Node &node) { return node.box.top() > clip.bottom() ? node.box.top() - clip.bottom() : clip.top() - node.box.bottom(); };
    std::vector<std::optional<QDBusPendingCall>> boxes(tops.size());
    for (size_t i = 0; i < tops.size(); ++i)
        if (tops[i].box.isEmpty())
            boxes[i] = call(tops[i].ref, componentInterface, "GetExtents", {windowCoordinates});
    for (size_t i = 0; i < tops.size(); ++i)
        if (boxes[i])
            tops[i].box = boxIn(answer(*boxes[i]));
    tops.erase(std::remove_if(tops.begin(), tops.end(), [&](const Node &top) {
        return top.box.isEmpty() || top.box.right() < clip.left() || top.box.left() > clip.right();
    }), tops.end());
    // The nearest first: of a page without an end nobody needs all.
    std::stable_sort(tops.begin(), tops.end(), [&](const Node &a, const Node &b) { return distance(a) < distance(b); });

    QList<Element> found;
    int letters = 0;
    size_t next = 0;
    bool full = false;
    while (next < tops.size() && !full && !late && deadline.remainingTime() > 20) {
        std::vector<Node> some(tops.begin() + next, tops.begin() + std::min(next + atOnce, tops.size()));
        next += some.size();
        for (Node &top : some) {
            top.parent = -1;
            // As wide as what shows, and as high as it takes.
            top.around.clip = QRect(clip.x(), -1000000, clip.width(), 2000000);
        }
        std::vector<Node> nodes = walk(some, placement, cache);
        nameByContents(nodes);
        placeHiddenToggles(nodes);
        dropRepeats(nodes);
        QList<Node *> kept;
        for (Node &node : nodes)
            if (!node.dropped && node.box.width() > 2 && node.box.height() > 2 && distance(node) >= 0)
                kept << &node;
        std::stable_sort(kept.begin(), kept.end(), [&](const Node *a, const Node *b) { return distance(*a) < distance(*b); });
        full = kept.size() > most - found.size();
        kept.resize(qMin<qsizetype>(kept.size(), most - found.size()));
        describe(kept);
        // Without the last answers nobody knows which of these are passwords.
        if (late)
            break;
        for (const Node *node : std::as_const(kept)) {
            Element element = elementOf(*node, placement, window);
            // There is no picture of it to read the rest from.
            if (kindOf(*node).type == Kind::Reading)
                element.name = clean(node->name, longestText);
            letters += int(element.name.size() + element.value.size());
            if (letters > mostLetters) {
                full = true;
                break;
            }
            element.box = placement.toDesktop(node->box, window);
            surroundings[window.address][element.bus + element.path] = {clip, true, node->around.error};
            found << element;
        }
    }
    *more = full || late || next < tops.size();
    sortForReading(found);
    return found;
}

// One object as read() would give it.
Element Accessibility::Private::look(const Ref &ref, const Placement &placement, const Window &window) {
    const Surroundings around = surroundings.value(window.address).value(ref.bus + ref.path, {placement.clip(), false, {}});
    std::vector<Node> nodes = walk(ref, around, placement);
    if (nodes.empty())
        return {};
    nameByContents(nodes);
    placeHiddenToggles(nodes);
    Node &node = nodes.front();
    const Kind::Type type = kindOf(node).type;
    if ((type == Kind::None && node.role != Menu) || (type == Kind::Row && node.name.isEmpty()) || node.shown().isEmpty())
        return {};
    describe({&node});
    return late ? Element() : elementOf(node, placement, window);
}

// The deepest object at a point of a window, by the app's own account.
Ref Accessibility::Private::hitTest(const QPoint &point, const Placement &placement) {
    auto deepest = [&] {
        // Some toolkits go straight to it, others one level at a time.
        Ref found = placement.frame;
        for (int depth = 0; depth < 50; ++depth) {
            const Ref deeper = refIn(answer(call(found, componentInterface, "GetAccessibleAtPoint",
                                                 {point.x(), point.y(), windowCoordinates})), found.bus);
            if (deeper.isNull() || deeper == found)
                break;
            found = deeper;
        }
        return found;
    };
    Ref hit = deepest();
    // Chromium says at once what the point before this one was on, if that is
    // around this one too, and only then asks the page. What it says after that
    // is right; when it still names something with more inside, it may be late.
    for (int again = 0; placement.toolkit == "Chromium" && again < 4 && !late; ++again) {
        QThread::msleep(10);
        hit = deepest();
        if (propertyIn(answer(property(hit, accessibleInterface, "ChildCount"))).toInt() == 0)
            break;
    }
    return hit;
}

// What gets a click in the middle of something: the thing itself, or what lies
// over it, such as a bar that stays put while the page moves, a banner or a
// dialog. What is drawn on it or right around it, such as the label and the
// picture of a checkbox, is part of it. Around is all a browser says at times.
Accessibility::Private::Top Accessibility::Private::onTop(const Ref &ref, const QRect &box, const Placement &placement, Ref *other) {
    const Ref hit = hitTest(box.center(), placement);
    if (hit.isNull() || hit == ref)
        return Itself;
    const auto upFrom = [&](Ref from) {
        QList<Ref> line;
        for (int height = 0; height < 24 && !from.isNull() && !(from == placement.frame) && !late; ++height) {
            line << from;
            from = parentIn(propertyIn(answer(property(from, accessibleInterface, "Parent"))), from.bus);
        }
        return line;
    };
    const QList<Ref> its = upFrom(hit), mine = upFrom(ref);
    if (late || its.contains(ref))
        return Itself;
    const auto shared = std::find_if(its.begin(), its.end(), [&](const Ref &one) { return mine.contains(one); });
    if (shared != its.end()) {
        const QRect around = boxIn(answer(call(*shared, componentInterface, "GetExtents", {windowCoordinates})));
        if (around.height() <= qMax(3 * box.height(), 120))
            return Itself;
    }
    if (hit == placement.frame || mine.contains(hit))
        return Around;
    if (other)
        *other = hit;
    return SomethingElse;
}

// Has the page scroll until something is in the middle of what it is in, clear
// of the bars many pages keep at their top and bottom.
void Accessibility::Private::toTheMiddle(const Ref &ref, const Placement &placement, const Window &window, QPoint *place) {
    QRect clip = surroundings.value(window.address).value(ref.bus + ref.path, {placement.clip(), false, {}}).clip & placement.clip();
    if (clip.isEmpty())
        clip = placement.clip();
    const QRect box = boxIn(answer(call(ref, componentInterface, "GetExtents", {windowCoordinates})));
    const QPoint there(qBound(clip.left(), box.left(), qMax(clip.left(), clip.right() - box.width())),
                       clip.center().y() - qMin(box.height(), clip.height()) / 2);
    if (place)
        *place = there;
    if (!holds(answer(call(ref, componentInterface, "ScrollToPoint", {windowCoordinates, there.x(), there.y()})), "b"))
        answer(call(ref, componentInterface, "ScrollTo", {anywhere}));
}

// From a label up to the button it is on; the label itself when it is on none.
Ref Accessibility::Private::holderOf(const Ref &hit, const Placement &placement) {
    Ref words, up = hit;
    for (int height = 0; height < 12 && !up.isNull() && !(up == placement.frame) && !late; ++height) {
        const QDBusPendingCall role = call(up, accessibleInterface, "GetRole"), states = call(up, accessibleInterface, "GetState"),
                               name = property(up, accessibleInterface, "Name"), parent = property(up, accessibleInterface, "Parent"),
                               count = property(up, accessibleInterface, "ChildCount");
        Node node;
        node.role = numberIn(answer(role));
        node.states = statesIn(answer(states));
        node.name = propertyIn(answer(name)).toString();
        node.children = propertyIn(answer(count)).toInt();
        const Kind::Type type = kindOf(node).type;
        if (type == Kind::Control || type == Kind::Row)
            return up;
        if (type == Kind::Reading && words.isNull())
            words = up;
        up = parentIn(propertyIn(answer(parent)), up.bus);
    }
    return words;
}

// The same without a hit test: down through everything around the point, where
// what comes later is on top.
Ref Accessibility::Private::search(const QPoint &point, const Placement &placement, const Window &window) {
    // Where things are in GTK 4 takes all of them to know.
    const std::vector<Node> nodes = spread(placement.frame, placement.isGtk4() ? placement.clip() : QRect(point, QSize(1, 1)), placement);
    if (nodes.empty())
        return {};
    const int found = topmostAt(nodes, qMax(0, floatingAt(nodes, point)), point);
    if (found < 0)
        return {};
    const Node &node = nodes[found];
    QHash<QString, Surroundings> &known = surroundings[window.address];
    if (!known.contains(node.ref.bus + node.ref.path))
        known[node.ref.bus + node.ref.path] = {placement.clip(), node.around.web, node.around.error};
    return node.ref;
}

// All there is from an object down, named and placed, for finding what is at a point.
std::vector<Node> Accessibility::Private::spread(const Ref &top, const QRect &area, const Placement &placement) {
    std::vector<Node> nodes = walk(top, {area, false, {}}, placement, cacheOf(placement));
    if (nodes.empty())
        return nodes;
    if (placement.isGtk4())
        addPadding(nodes);
    nameByContents(nodes);
    dropRepeats(nodes);
    return nodes;
}

Accessibility::Accessibility(const QString &busAddress) : d(std::make_unique<Private>()) {
    d->givenAddress = busAddress;
    d->seenRepairs = repairs;
}

Accessibility::~Accessibility() { d->hangUp(); }

// All there is in view in a window, as it comes.
std::vector<Node> Accessibility::Private::onShow(const Window &window, Placement *placement, Cache *cache) {
    if (!place(window, placement))
        return {};
    *cache = cacheOf(*placement);
    return walk(placement->frame, {placement->clip(), false, {}}, *placement, *cache);
}

QList<Node *> Accessibility::Private::worthTelling(std::vector<Node> &nodes, const Placement &placement, bool stopped) {
    if (placement.isGtk4() && !stopped)
        addPadding(nodes);
    nameByContents(nodes);
    placeHiddenToggles(nodes);
    dropRepeats(nodes);
    QList<Node *> kept;
    for (Node &node : nodes)
        if (!node.dropped && node.shown().width() > 2 && node.shown().height() > 2 && !(node.ref == placement.frame))
            kept << &node;
    return kept;
}

void Accessibility::Private::tellWhereListsGoOn(const std::vector<Node> &nodes, const QList<Node *> &kept) {
    QHash<int, Node *> lowest;
    for (Node *node : kept) {
        int list = node->parent;
        while (list >= 0 && !holdsRows(nodes[list].role))
            list = nodes[list].parent;
        if (list < 0 || !nodes[list].goesOn)
            continue;
        Node *&last = lowest[list];
        // The first thing in the lowest row, which is where a reader is told.
        if (!last || node->box.center().y() > last->box.bottom())
            last = node;
    }
    for (Node *last : std::as_const(lowest))
        last->last = true;
}

Accessibility::Result Accessibility::names(const Window &window, int budget) {
    d->start(budget);
    Result result;
    if (!d->connect()) {
        result.broken = d->broken;
        return result;
    }
    Placement placement;
    Cache cache;
    std::vector<Node> nodes = d->onShow(window, &placement, &cache);
    QHash<QString, Surroundings> &around = d->surroundings[window.address];
    // Somebody can look out for something here for hours.
    if (around.size() > mostNodes)
        around.clear();
    for (const Node *node : d->worthTelling(nodes, placement, d->late)) {
        Element element = d->elementOf(*node, placement, window);
        if (element.box.isEmpty())
            continue;
        element.id = int(result.elements.size()) + 1;
        element.name = clean(node->name, longestName);
        element.value.clear();
        // One of them can be the next to be pressed.
        around[element.bus + element.path] = node->around;
        result.elements << element;
    }
    result.complete = !result.elements.isEmpty() && !d->late && !d->cut;
    d->finish();
    return result;
}

Accessibility::Result Accessibility::read(const Window &window, int budget, int limit, int further) {
    d->start(budget);
    Result result;
    if (!d->connect()) {
        result.note = d->trouble;
        result.broken = d->broken;
        return result;
    }
    // What was found still has to be described when a slow app has used up its time.
    const QDeadlineTimer whole = d->deadline;
    d->deadline = QDeadlineTimer(qMax<qint64>(1, whole.remainingTime() * 8 / 10), Qt::PreciseTimer);
    Placement placement;
    Cache cache;
    std::vector<Node> nodes = d->onShow(window, &placement, &cache);
    const bool stopped = d->late;
    d->deadline = whole;
    QList<Node *> kept = d->worthTelling(nodes, placement, stopped);
    auto rank = [](const Node *node) {
        const bool reading = kindOf(*node).type == Kind::Reading || node->role == RowHeader || node->role == TableRowHeader;
        return node->states & Focused ? 0 : reading ? 2 : 1;
    };
    std::stable_sort(kept.begin(), kept.end(), [&](const Node *a, const Node *b) { return rank(a) < rank(b); });
    const bool fits = kept.size() <= limit;
    kept.resize(qMin<qsizetype>(kept.size(), limit));
    d->tellWhereListsGoOn(nodes, kept);
    d->describe(kept);

    // Windows come and go; what is known of old ones isn't worth keeping.
    if (d->placements.size() > 50) {
        d->placements = {{window.address, placement}};
        d->surroundings.clear();
    }
    QHash<QString, Surroundings> &around = d->surroundings[window.address];
    // Asked only what has the keyboard, the rest is still as it was.
    if (limit > 1)
        around.clear();
    for (const Node *node : std::as_const(kept)) {
        const Element element = d->elementOf(*node, placement, window);
        if (element.box.isEmpty())
            continue;
        around[element.bus + element.path] = node->around;
        result.elements << element;
    }
    sortForReading(result.elements);
    for (qsizetype i = 0; i < result.elements.size(); ++i)
        result.elements[i].id = int(i) + 1;
    result.complete = fits && !d->late && !d->cut;
    result.slow = d->late;
    result.many = !fits || d->cut;
    // What shows comes first, so only when that is all there and time is left.
    if (further > 0 && result.complete && !d->passedBy.empty()) {
        d->deadline = QDeadlineTimer(qMin<qint64>(120, whole.remainingTime()), Qt::PreciseTimer);
        result.beyond = d->beyond(placement, window, cache, further, &result.moreBeyond);
        for (qsizetype i = 0; i < result.beyond.size(); ++i)
            result.beyond[i].id = int(result.elements.size() + i) + 1;
    }
    if (stopped && result.elements.isEmpty())
        result.note = tr("This app didn't say in time what is in its window, so Omargo goes by the picture alone.");
    d->finish();
    return result;
}

Element Accessibility::refresh(const Element &element, const Window &window, int budget) {
    d->start(budget);
    Placement placement;
    if (!element.isValid() || !d->connect())
        return {};
    Element now;
    if (d->placeAgain(window, &placement))
        now = d->look({element.bus, element.path}, placement, window);
    d->finish();
    if (now.box.isEmpty() || now.role != element.role || now.name != element.name)
        return {};
    now.id = element.id;
    return now;
}

std::optional<QString> Accessibility::over(const Element &element, const Window &window, int budget) {
    d->start(budget);
    Placement placement;
    const Ref ref{element.bus, element.path};
    std::optional<QString> found;
    if (element.isValid() && d->connect() && d->surroundings.value(window.address).value(ref.bus + ref.path).web && d->placeAgain(window, &placement)) {
        const QRect box = boxIn(d->answer(d->call(ref, componentInterface, "GetExtents", {windowCoordinates})));
        Ref other;
        if (!box.isEmpty() && d->onTop(ref, box, placement, &other) == Private::SomethingElse && !d->late) {
            const Ref holder = d->holderOf(other, placement);
            found = clean(propertyIn(d->answer(d->property(holder.isNull() ? other : holder, accessibleInterface, "Name"))).toString(), longestLabel);
        }
    }
    d->finish();
    return found;
}

Element Accessibility::bring(const Element &element, const Window &window, int budget) {
    d->start(budget);
    Placement placement;
    if (!element.isValid() || !d->connect() || !d->placeAgain(window, &placement))
        return {};
    const Ref ref{element.bus, element.path};
    const auto box = [&] { return boxIn(d->answer(d->call(ref, componentInterface, "GetExtents", {windowCoordinates}))); };
    QPoint middle;
    d->toTheMiddle(ref, placement, window, &middle);
    // Some pages glide there, and a click on the way lands on something else.
    // The browser only tells now and then where things are by then, but does
    // know what is at a point.
    constexpr int startsWithin = 200;
    QElapsedTimer since;
    since.start();
    Private::Top top = Private::SomethingElse;
    QRect before;
    while (!d->late && !d->deadline.hasExpired()) {
        const QRect now = box();
        const bool there = qAbs(now.top() - middle.y()) <= 2;
        if (!now.isEmpty() && now == before && (there || since.elapsed() > startsWithin)) {
            top = placement.clip().contains(now.center()) ? d->onTop(ref, now, placement) : Private::SomethingElse;
            if (top == Private::Itself && box() == now)
                break;
        }
        before = now;
        QThread::msleep(16);
    }
    Element now;
    if (!d->late && top != Private::SomethingElse)
        now = d->look(ref, placement, window);
    d->finish();
    if (now.box.isEmpty() || now.role != element.role || bare(now.name) != bare(clean(element.name, longestLabel)))
        return {};
    now.id = element.id;
    return now;
}

Element Accessibility::enter(const Element &element, const Window &window, int budget) {
    d->start(budget);
    Placement placement;
    if (!element.isValid() || !d->connect() || !d->placeAgain(window, &placement))
        return {};
    const Ref ref{element.bus, element.path};
    const auto has = [&] { return bool(statesIn(d->answer(d->call(ref, accessibleInterface, "GetState"))) & Focused); };
    bool focused = has();
    // It had the keyboard already, and may have been scrolled away since.
    bool asked = !focused;
    if (!focused && holds(d->answer(d->call(ref, componentInterface, "GrabFocus")), "b"))
        while (!(focused = has()) && !d->late && !d->deadline.hasExpired())
            QThread::msleep(8);
    Element now;
    // Most pages have it in view by then, and some glide there.
    while (focused && !d->late) {
        now = d->look(ref, placement, window);
        if (!now.box.isEmpty() || d->deadline.hasExpired())
            break;
        if (!asked)
            d->toTheMiddle(ref, placement, window);
        asked = true;
        QThread::msleep(16);
    }
    d->finish();
    if (now.box.isEmpty() || !now.focused || now.role != element.role || bare(now.name) != bare(clean(element.name, longestLabel)))
        return {};
    now.id = element.id;
    return now;
}

QList<Element> Accessibility::again(const QList<Element> &elements, const Window &window, int budget) {
    d->start(budget);
    QList<Element> now(elements.size());
    Placement placement;
    if (!d->connect() || !d->placeAgain(window, &placement))
        return now;
    d->further = d->whole = true;
    for (qsizetype i = 0; i < elements.size() && !d->late; ++i) {
        const Element &element = elements[i];
        Node top;
        top.ref = {element.bus, element.path};
        top.around.clip = QRect(-1000000, -1000000, 2000000, 2000000);
        top.around.sheets = element.role == "spreadsheet";
        std::vector<Node> nodes = d->walk({top}, placement);
        if (nodes.empty())
            continue;
        d->nameByContents(nodes);
        d->describe({&nodes.front()});
        const Element found = d->elementOf(nodes.front(), placement, window);
        if (d->late || found.role != element.role)
            continue;
        now[i] = found;
        now[i].id = element.id;
    }
    d->finish();
    return now;
}

Element Accessibility::at(const QPoint &point, const Window &window, int budget) {
    d->start(budget);
    Placement placement;
    if (!window.geometry.contains(point) || !d->connect())
        return {};
    Element element;
    if (d->placeAgain(window, &placement)) {
        const QPoint inside = placement.toWindow(point, window);
        // GTK 4's own answer is as far off as its boxes are: see addPadding().
        const Ref hit = placement.isGtk4() ? placement.frame : d->hitTest(inside, placement);
        Ref found = d->holderOf(hit, placement);
        // On a table's header, GTK 3 and Qt say no more than that it is the table.
        if (found.isNull() && (hit == placement.frame || holdsRows(numberIn(d->answer(d->call(hit, accessibleInterface, "GetRole"))))))
            found = d->search(inside, placement, window);
        if (!found.isNull())
            element = d->look(found, placement, window);
    }
    d->finish();
    if (!element.box.contains(point))
        return {};
    element.id = 1;
    return element;
}

// The item of a menu that is at a point, told as the rest is but not cut off at
// the edge of the window.
std::optional<Element> Accessibility::Private::inMenu(std::vector<Node> &nodes, const QPoint &point, const Placement &placement, const Window &window) {
    const int menu = nodes.empty() ? -1 : nodes[0].role == PopupMenu || nodes[0].role == Menu ? 0 : floatingAt(nodes, point);
    if (menu < 0)
        return {};
    const int found = topmostAt(nodes, menu, point);
    if (late || found < 0 || found == menu)
        return Element();
    describe({&nodes[found]});
    Element element = elementOf(nodes[found], placement, window);
    element.box = placement.toDesktop(nodes[found].box, window);
    element.id = 1;
    return late ? Element() : element;
}

std::optional<Element> Accessibility::menuAt(const QPoint &point, const Window &window, int budget) {
    d->start(budget);
    Placement placement;
    if (!d->connect() || !d->placeAgain(window, &placement))
        return {};
    std::optional<Element> found;
    const QPoint inside = placement.toWindow(point, window);
    const QRect everywhere(-1000000, -1000000, 2000000, 2000000);
    // To many apps an open menu is a window of its own. Where that is only shows
    // from where they think that both of them are.
    struct Question {
        Ref ref;
        QDBusPendingCall role, states, onScreen, box, children;
    };
    std::vector<Question> questions;
    for (const Ref &root : d->appsOf(window.pid))
        for (const Ref &ref : refsIn(d->answer(d->call(root, accessibleInterface, "GetChildren")), root.bus).mid(0, 64))
            if (!(ref == placement.frame) && ref.bus == placement.frame.bus)
                questions.push_back({ref, d->call(ref, accessibleInterface, "GetRole"), d->call(ref, accessibleInterface, "GetState"),
                                     d->call(ref, componentInterface, "GetExtents", {screenCoordinates}),
                                     d->call(ref, componentInterface, "GetExtents", {windowCoordinates}), d->call(ref, accessibleInterface, "GetChildren")});
    const QRect frame = questions.empty() ? QRect() : boxIn(d->answer(d->call(placement.frame, componentInterface, "GetExtents", {screenCoordinates})));
    for (const Question &question : questions) {
        Node node;
        node.role = numberIn(d->answer(question.role));
        node.states = statesIn(d->answer(question.states));
        const QRect onScreen = boxIn(d->answer(question.onScreen)), box = boxIn(d->answer(question.box));
        const QList<Ref> children = refsIn(d->answer(question.children), question.ref.bus);
        const auto isMenu = [](int role) { return role == Menu || role == PopupMenu; };
        if (!node.isShowing()
            || (!isMenu(node.role) && (children.size() != 1 || !isMenu(numberIn(d->answer(d->call(children.constFirst(), accessibleInterface, "GetRole")))))))
            continue;
        if (d->late || onScreen.isEmpty() || frame.isEmpty() || onScreen.topLeft() == frame.topLeft()) {
            if (!found)
                found = Element();
            continue;
        }
        Placement there = placement;
        // Where the window's own corner would be for this menu.
        there.origin = placement.origin - placement.box.topLeft() + frame.topLeft() - onScreen.topLeft() + box.topLeft();
        const QPoint in = there.toWindow(point, window);
        if (!box.contains(in))
            continue;
        std::vector<Node> nodes = d->spread(isMenu(node.role) ? question.ref : children.constFirst(), everywhere, there);
        found = d->inMenu(nodes, in, there, window).value_or(Element());
    }
    // One that hangs out of the window is in the same tree. Within the window
    // at() knows of it already.
    if (!found && !window.geometry.contains(point)) {
        std::vector<Node> nodes = d->spread(placement.frame, everywhere, placement);
        found = d->inMenu(nodes, inside, placement, window);
    }
    d->finish();
    return found;
}

namespace {

const QStringList restart{"--user", "restart", "at-spi-dbus-bus.service"};

// What went wrong with it, or an empty text.
QString outcome(QProcess &systemctl, bool ended) {
    if (ended && systemctl.exitStatus() == QProcess::NormalExit && systemctl.exitCode() == 0) {
        ++repairs;
        return {};
    }
    const QString reason = QString::fromLocal8Bit(systemctl.readAllStandardError()).simplified();
    return reason.isEmpty() ? Accessibility::tr("The part of your desktop that tells buttons and text apart could not be restarted.")
                            : Accessibility::tr("The part of your desktop that tells buttons and text apart could not be restarted: %1").arg(reason);
}

} // namespace

void Accessibility::repair(QObject *asker, std::function<void(const QString &)> done) {
    auto *systemctl = new QProcess(asker);
    QObject::connect(systemctl, &QProcess::finished, asker, [systemctl, done] {
        systemctl->deleteLater();
        done(outcome(*systemctl, true));
    });
    QObject::connect(systemctl, &QProcess::errorOccurred, asker, [systemctl, done](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        systemctl->deleteLater();
        done(outcome(*systemctl, false));
    });
    QTimer::singleShot(5000, systemctl, &QProcess::kill);
    systemctl->start("systemctl", restart);
}
