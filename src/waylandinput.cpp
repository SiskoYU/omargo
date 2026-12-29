#include "waylandinput.h"

#include <QElapsedTimer>
#include <QSet>
#include <QThread>
#include <QVector>

#include <sys/mman.h>
#include <unistd.h>

#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "virtual-keyboard-unstable-v1-client-protocol.h"
#include "waylandwait.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"

namespace {

// xkb keycodes are the kernel's plus eight.
constexpr int xkbOffset = 8;

// The places of the letters, digits and punctuation on a keyboard. Characters
// no US keyboard has go through a keymap made for them, on these keys only:
// browsers look at where a key is as well as at what it says, and would take
// one in Escape's place for Escape.
const QList<int> &characterKeys() {
    static const QList<int> keys = [] {
        QList<int> found;
        for (const auto &[first, last] : {std::pair(2, 13), std::pair(16, 27), std::pair(30, 41), std::pair(43, 53)})
            for (int key = first; key <= last; ++key)
                found << key;
        return found;
    }();
    return keys;
}

quint32 now() {
    static QElapsedTimer clock = [] {
        QElapsedTimer timer;
        timer.start();
        return timer;
    }();
    return quint32(clock.elapsed());
}

xkb_keysym_t symbolFor(uint character) {
    return character == '\n' ? XKB_KEY_Return : character == '\t' ? XKB_KEY_Tab : xkb_utf32_to_keysym(character);
}

} // namespace

struct WaylandInput::Private {
    using Going = Input::Going;
    wl_display *display = nullptr;
    wl_registry *registry = nullptr;
    wl_seat *seat = nullptr;
    zwlr_virtual_pointer_manager_v1 *pointerManager = nullptr;
    zwp_virtual_keyboard_manager_v1 *keyboardManager = nullptr;
    zwlr_virtual_pointer_v1 *pointer = nullptr;
    // Shortcuts need the key positions of a normal keyboard, since some apps
    // look at those; text needs whatever characters it has. So, more keyboards.
    zwp_virtual_keyboard_v1 *shortcuts = nullptr;
    // Two for text, in turns. An input method between the keyboard and the apps
    // (Omarchy has fcitx5 there) is told of the keys of another keyboard, and
    // not of new ones on the same: it would write the next text with the keys
    // of the last, and "café" comes out as something else entirely.
    zwp_virtual_keyboard_v1 *text[2] = {};
    int turn = 0;
    xkb_context *context = nullptr;
    xkb_keymap *keymap = nullptr;
    QSet<int> buttonsDown;
    QString error;
    bool tried = false;

    static void announce(void *data, wl_registry *registry, uint32_t name, const char *interface, uint32_t version) {
        auto *d = static_cast<Private *>(data);
        if (!qstrcmp(interface, wl_seat_interface.name) && !d->seat)
            d->seat = static_cast<wl_seat *>(wl_registry_bind(registry, name, &wl_seat_interface, 1));
        else if (!qstrcmp(interface, zwlr_virtual_pointer_manager_v1_interface.name))
            d->pointerManager = static_cast<zwlr_virtual_pointer_manager_v1 *>(
                wl_registry_bind(registry, name, &zwlr_virtual_pointer_manager_v1_interface, qMin(version, 2u)));
        else if (!qstrcmp(interface, zwp_virtual_keyboard_manager_v1_interface.name))
            d->keyboardManager = static_cast<zwp_virtual_keyboard_manager_v1 *>(
                wl_registry_bind(registry, name, &zwp_virtual_keyboard_manager_v1_interface, 1));
    }
    static void withdraw(void *, wl_registry *, uint32_t) {}

    bool uploadKeymap(zwp_virtual_keyboard_v1 *keyboard, const QByteArray &map) {
        const int file = memfd_create("omargo-keymap", MFD_CLOEXEC);
        if (file < 0)
            return false;
        const qsizetype size = map.size() + 1;
        const bool written = ::write(file, map.constData(), size_t(size)) == size;
        if (written)
            zwp_virtual_keyboard_v1_keymap(keyboard, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, file, uint32_t(size));
        wl_display_flush(display);
        ::close(file);
        return written;
    }

    // Whether what was sent has come through; a compositor that refuses closes the
    // connection. After that nothing does until there is a new one, but a button may
    // still be let go of in one that only hangs.
    bool sync() {
        if (error.isEmpty() && WaylandWait::roundTrip(display))
            return true;
        const bool closed = wl_display_get_error(display) != 0;
        if (error.isEmpty())
            error = closed ? WaylandInput::tr("The compositor closed the input connection.") : WaylandInput::tr("The compositor doesn't answer.");
        wl_display_flush(display);
        return false;
    }

    void disconnect() {
        for (zwp_virtual_keyboard_v1 *keyboard : text)
            if (keyboard)
                zwp_virtual_keyboard_v1_destroy(keyboard);
        if (shortcuts)
            zwp_virtual_keyboard_v1_destroy(shortcuts);
        if (pointer)
            zwlr_virtual_pointer_v1_destroy(pointer);
        if (display) {
            wl_display_flush(display);
            wl_display_disconnect(display);
        }
        display = nullptr;
        registry = nullptr;
        seat = nullptr;
        pointerManager = nullptr;
        keyboardManager = nullptr;
        pointer = nullptr;
        text[0] = text[1] = shortcuts = nullptr;
        // Which buttons are down stays: the app that got them is still waiting.
    }

    void letGo() {
        for (int button : std::as_const(buttonsDown))
            zwlr_virtual_pointer_v1_button(pointer, now(), uint32_t(button), WL_POINTER_BUTTON_STATE_RELEASED);
        if (!buttonsDown.isEmpty())
            zwlr_virtual_pointer_v1_frame(pointer);
        buttonsDown.clear();
    }

    bool connect() {
        disconnect();
        error.clear();
        display = wl_display_connect(nullptr);
        if (!display) {
            error = WaylandInput::tr("No Wayland compositor to talk to.");
            return false;
        }
        static const wl_registry_listener listener{announce, withdraw};
        registry = wl_display_get_registry(display);
        wl_registry_add_listener(registry, &listener, this);
        if (!sync()) {
            disconnect();
            return false;
        }
        if (!seat || !pointerManager || !keyboardManager) {
            error = WaylandInput::tr("This compositor offers no virtual pointer and keyboard.");
            disconnect();
            return false;
        }
        pointer = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(pointerManager, seat);
        // Before anything else, or the next move would drag what was pressed before.
        letGo();
        shortcuts = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(keyboardManager, seat);
        for (zwp_virtual_keyboard_v1 *&keyboard : text)
            keyboard = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(keyboardManager, seat);

        if (!context)
            context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
        if (!keymap) {
            const xkb_rule_names names{"evdev", "pc105", "us", "", ""};
            keymap = xkb_keymap_new_from_names(context, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
        }
        char *map = keymap ? xkb_keymap_get_as_string(keymap, XKB_KEYMAP_FORMAT_TEXT_V1) : nullptr;
        const bool uploaded = map && uploadKeymap(shortcuts, map);
        free(map);
        if (!uploaded || !sync()) {
            if (error.isEmpty())
                error = WaylandInput::tr("The virtual keyboard has no key layout.");
            disconnect();
            return false;
        }
        return true;
    }

    // The key that gives this symbol without modifiers, or with shift. The
    // ordinary keys go first: the layout also has a key of its own for "$",
    // which is on no real keyboard, and which browsers don't know.
    int keycodeFor(xkb_keysym_t symbol, bool *shift) const {
        const int least = int(xkb_keymap_min_keycode(keymap)), most = qMin(255, int(xkb_keymap_max_keycode(keymap)));
        for (const auto &[first, last] : {std::pair(10, 65), std::pair(least, most)}) {
            for (int level = 0; level < 2; ++level) {
                for (int code = first; code <= last; ++code) {
                    const xkb_keysym_t *symbols = nullptr;
                    const int count = xkb_keymap_key_get_syms_by_level(keymap, xkb_keycode_t(code), 0, xkb_level_index_t(level), &symbols);
                    if (count == 1 && symbols[0] == symbol) {
                        *shift = level == 1;
                        return code;
                    }
                }
            }
        }
        return -1;
    }

    void press(zwp_virtual_keyboard_v1 *keyboard, int key) {
        zwp_virtual_keyboard_v1_key(keyboard, now(), uint32_t(key), WL_KEYBOARD_KEY_STATE_PRESSED);
        zwp_virtual_keyboard_v1_key(keyboard, now(), uint32_t(key), WL_KEYBOARD_KEY_STATE_RELEASED);
    }

    bool typeKeys(const QList<uint> &characters, const QList<QPair<int, bool>> &keys, const Going &going) {
        const uint32_t shiftMask = 1u << xkb_keymap_mod_get_index(keymap, XKB_MOD_NAME_SHIFT);
        const auto hold = [&](bool down) {
            zwp_virtual_keyboard_v1_key(shortcuts, now(), 42, down ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED);
            zwp_virtual_keyboard_v1_modifiers(shortcuts, down ? shiftMask : 0, 0, 0, 0);
        };
        bool shifted = false, sent = true, whole = true;
        for (qsizetype i = 0; i < keys.size(); ++i) {
            const auto [key, shift] = keys[i];
            whole = sent && going(characters[i]);
            if (!whole)
                break;
            if (shift != shifted)
                hold(shift);
            shifted = shift;
            press(shortcuts, key);
            sent = sync();
            QThread::msleep(2);
        }
        if (shifted)
            hold(false);
        return sync() && sent && whole;
    }

    // Any character there is, through a keymap that has just these.
    bool typeAnything(const QList<uint> &characters, const Going &going) {
        for (qsizetype start = 0; start < characters.size();) {
            // A key for each different character in this batch. Enter, Tab and
            // Space stay in their own places, for the same browsers.
            QHash<uint, int> keyOf{{'\n', 28}, {'\t', 15}, {' ', 57}};
            QList<int> presses;
            qsizetype i = start, used = 0;
            for (; i < characters.size(); ++i) {
                if (!keyOf.contains(characters[i])) {
                    if (used == characterKeys().size())
                        break;
                    keyOf.insert(characters[i], characterKeys()[used++]);
                }
                presses << keyOf.value(characters[i]);
            }
            const QList<uint> batch = characters.mid(start, i - start);
            start = i;

            QByteArray codes, symbols;
            for (auto key = keyOf.cbegin(); key != keyOf.cend(); ++key) {
                const xkb_keysym_t symbol = symbolFor(key.key());
                char name[64];
                if (symbol == XKB_KEY_NoSymbol || xkb_keysym_get_name(symbol, name, sizeof name) < 1)
                    return false;
                const QByteArray label = "<K" + QByteArray::number(key.value()) + ">";
                codes += label + " = " + QByteArray::number(key.value() + xkbOffset) + ";\n";
                symbols += "key " + label + " {[" + name + "]};\n";
            }
            const QByteArray map = "xkb_keymap {\nxkb_keycodes \"omargo\" {\nminimum = 8;\nmaximum = 255;\n" + codes
                + "};\nxkb_types \"omargo\" { include \"complete\" };\nxkb_compatibility \"omargo\" { include \"complete\" };\n"
                  "xkb_symbols \"omargo\" {\n" + symbols + "};\n};\n";
            turn = 1 - turn;
            if (!uploadKeymap(text[turn], map) || !sync())
                return false;
            // Apps need a moment to load a keymap before the keys it explains.
            QThread::msleep(20);
            for (qsizetype n = 0; n < presses.size(); ++n) {
                if (!going(batch[n]))
                    return false;
                press(text[turn], presses[n]);
                if (!sync())
                    return false;
                QThread::msleep(2);
            }
            QThread::msleep(20);
        }
        return true;
    }
};

WaylandInput::WaylandInput(QObject *parent) : Input(parent), d(std::make_unique<Private>()) {}

WaylandInput::~WaylandInput() {
    releaseAll();
    d->disconnect();
    if (d->keymap)
        xkb_keymap_unref(d->keymap);
    if (d->context)
        xkb_context_unref(d->context);
}

QString WaylandInput::error() const { return d->error; }

// A compositor restart drops the connection, so try it before relying on it. What is
// left of a broken one goes at once: its keyboards have the same names as the next.
bool WaylandInput::connected() {
    if (d->display && d->sync())
        return true;
    d->disconnect();
    return false;
}

bool WaylandInput::ready() { return connected() || d->connect(); }

void WaylandInput::moveTo(const QPointF &position, const QRect &layout) {
    if (!d->pointer || layout.isEmpty())
        return;
    const uint32_t x = uint32_t(qBound(0.0, position.x() - layout.x(), layout.width() - 1.0));
    const uint32_t y = uint32_t(qBound(0.0, position.y() - layout.y(), layout.height() - 1.0));
    zwlr_virtual_pointer_v1_motion_absolute(d->pointer, now(), x, y, uint32_t(layout.width()), uint32_t(layout.height()));
    zwlr_virtual_pointer_v1_frame(d->pointer);
    d->sync();
}

void WaylandInput::button(Button button, bool pressed) {
    if (!d->pointer)
        return;
    zwlr_virtual_pointer_v1_button(d->pointer, now(), button, pressed ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED);
    zwlr_virtual_pointer_v1_frame(d->pointer);
    if (pressed)
        d->buttonsDown << button;
    // One that isn't known to be up again still is for releaseAll() to let go of.
    if (d->sync() && !pressed)
        d->buttonsDown.remove(button);
}

void WaylandInput::scroll(int horizontal, int vertical) {
    if (!d->pointer)
        return;
    const auto notch = [this](uint32_t axis, int direction) {
        zwlr_virtual_pointer_v1_axis_source(d->pointer, WL_POINTER_AXIS_SOURCE_WHEEL);
        zwlr_virtual_pointer_v1_axis_discrete(d->pointer, now(), axis, wl_fixed_from_int(15 * direction), direction);
        zwlr_virtual_pointer_v1_frame(d->pointer);
        d->sync();
    };
    for (int i = 0; i < qAbs(vertical); ++i)
        notch(WL_POINTER_AXIS_VERTICAL_SCROLL, vertical > 0 ? 1 : -1);
    for (int i = 0; i < qAbs(horizontal); ++i)
        notch(WL_POINTER_AXIS_HORIZONTAL_SCROLL, horizontal > 0 ? 1 : -1);
}

bool WaylandInput::combination(const QStringList &keys) {
    if (!d->shortcuts || keys.isEmpty())
        return false;
    struct Modifier { const char *name; int code; uint32_t mask; };
    static const QHash<QString, Modifier> modifiers{
        {"shift", {XKB_MOD_NAME_SHIFT, 42, 0}}, {"ctrl", {XKB_MOD_NAME_CTRL, 29, 0}},
        {"alt", {XKB_MOD_NAME_ALT, 56, 0}}, {"super", {XKB_MOD_NAME_LOGO, 125, 0}}};

    QList<int> held;
    uint32_t mask = 0;
    int key = -1;
    for (const QString &name : keys) {
        if (const auto modifier = modifiers.constFind(name); modifier != modifiers.constEnd()) {
            held << modifier->code;
            mask |= 1u << xkb_keymap_mod_get_index(d->keymap, modifier->name);
            continue;
        }
        bool shift = false;
        // Some of the desktop's own shortcuts are about a place on the keyboard.
        if (name.startsWith("code:"))
            key = name.mid(5).toInt();
        else
            key = d->keycodeFor(xkb_keysym_from_name(name.toUtf8().constData(), XKB_KEYSYM_CASE_INSENSITIVE), &shift);
        if (key < xkbOffset)
            return false;
        key -= xkbOffset;
        if (shift && !keys.contains("shift")) {
            held << 42;
            mask |= 1u << xkb_keymap_mod_get_index(d->keymap, XKB_MOD_NAME_SHIFT);
        }
    }
    for (int code : held)
        zwp_virtual_keyboard_v1_key(d->shortcuts, now(), uint32_t(code), WL_KEYBOARD_KEY_STATE_PRESSED);
    zwp_virtual_keyboard_v1_modifiers(d->shortcuts, mask, 0, 0, 0);
    if (key >= 0) {
        zwp_virtual_keyboard_v1_key(d->shortcuts, now(), uint32_t(key), WL_KEYBOARD_KEY_STATE_PRESSED);
        d->sync();
        QThread::msleep(8);
        zwp_virtual_keyboard_v1_key(d->shortcuts, now(), uint32_t(key), WL_KEYBOARD_KEY_STATE_RELEASED);
    }
    for (qsizetype i = held.size() - 1; i >= 0; --i)
        zwp_virtual_keyboard_v1_key(d->shortcuts, now(), uint32_t(held[i]), WL_KEYBOARD_KEY_STATE_RELEASED);
    zwp_virtual_keyboard_v1_modifiers(d->shortcuts, 0, 0, 0, 0);
    return d->sync();
}

bool WaylandInput::type(const QString &text, const Going &going) {
    if (!d->text[0])
        return false;
    QString plain = text;
    plain.remove('\r');
    const QList<uint> characters = plain.toUcs4();
    // Text a US keyboard can write goes out as somebody would type it, with
    // shift where it takes that; every app understands it.
    QList<QPair<int, bool>> keys;
    for (uint character : characters) {
        bool shift = false;
        const int key = d->keycodeFor(symbolFor(character), &shift);
        if (key < 0)
            break;
        keys << qMakePair(key - xkbOffset, shift);
    }
    return keys.size() == characters.size() ? d->typeKeys(characters, keys, going) : d->typeAnything(characters, going);
}

void WaylandInput::stir() {
    if (!d->shortcuts)
        return;
    // F24. Only let go of, never pressed, so there is nothing for an app to do.
    zwp_virtual_keyboard_v1_key(d->shortcuts, now(), 194, WL_KEYBOARD_KEY_STATE_RELEASED);
    d->sync();
}

void WaylandInput::releaseAll() {
    if (!d->display)
        return;
    d->letGo();
    if (d->shortcuts)
        zwp_virtual_keyboard_v1_modifiers(d->shortcuts, 0, 0, 0, 0);
    wl_display_flush(d->display);
}
