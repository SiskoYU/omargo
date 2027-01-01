#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>

class Hyprland;

// The shortcuts the user's desktop has, their own ones included, with what each
// is for. Omargo presses them instead of looking for another way: "Toggle window
// floating/tiling" is one key, and a terminal with a command in it is not.
class Binds : public QObject {
    Q_OBJECT

public:
    struct Bind {
        QString does; // As the desktop describes it: "Move window to left monitor".
        QStringList keys; // For Input::combination().
        bool starts = false; // Runs a program, which takes a moment to show.
        // No keys of the desktop's, but something that Omargo does by a name of its own,
        // because the key for it does one thing now and another a moment later:
        // "record", "record sound microphone", "record stop".
        QString own = QString();
    };

    explicit Binds(Hyprland *hyprland, QObject *parent = nullptr);

    const QList<Bind> &all() const;
    // Those without keys, that go with them.
    void add(const QList<Bind> &own);
    // By what it does, however it is capitalised. Null when there is none.
    const Bind *find(const QString &does) const;
    // What slides over the desktop and goes away again with the same key: the scratchpad,
    // and the Quake console. So whoever wants it open has to know whether it already is.
    struct Place {
        const Bind *key = nullptr; // Null when there is no such place, or no telling which.
        bool isOpen = false, isHere = false; // Here: on the monitor they work on.
        QString workspace; // When it is open, as Window has it.
    };
    // Called: "scratchpad", "chat scratch pad", without "the" or "my".
    Place place(const QString &called) const;
    // By what is pressed, as Input::parseCombination() gives it.
    const Bind *pressedBy(const QStringList &keys) const;
    // All of them on a line, for a model: "Full screen; Switch to workspace 1-10".
    QString listed() const;
    // For who has never used Omargo: how many there are (count), and at most three to
    // show (examples: {does, keys}), such as "Full screen" with "super + F".
    Q_INVOKABLE QVariantMap introduction() const;

private:
    Hyprland *m_hyprland;
    QList<Bind> m_own;
    mutable QList<Bind> m_all;
    mutable bool m_known = false;
};
