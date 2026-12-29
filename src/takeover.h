#pragma once

#include <QObject>
#include <QStringList>
#include <QTimer>

class Hyprland;

// Notices the user's own mouse and keyboard while a task runs, so that they
// always win. Hyprland does the telling, through bindings made at run time that
// let everything through and leave Omargo's own input out; nothing is written to
// the user's configuration, and nothing is registered when no task runs and the
// panel is closed.
//
// It learns that a key was pressed, never which one.
class Takeover : public QObject {
    Q_OBJECT

public:
    explicit Takeover(Hyprland *hyprland, QObject *parent = nullptr);
    ~Takeover() override;

    // Omargo's own, as Hyprland calls them; anything else is the user.
    void setOwn(const QStringList &keyboards, const QStringList &pointers);
    // While a task is at work, everything; beside an open panel only a click,
    // which takes the keyboard to where it lands. The panel gets Escape itself.
    enum Watch { Nothing, Clicks, ClicksAndEscape, Everything };
    void watch(Watch what);
    Watch watching() const { return m_watching; }
    // Whether it hears of everything, and Hyprland is asked once more when it had
    // refused. When it doesn't, Escape and the mouse stop nothing, so nothing may be
    // pressed or typed then.
    bool works();

signals:
    // It should have been told of everything while a task is at work, and that didn't go,
    // also when it was asked again.
    void failed();
    void escape();
    void mouse();
    void key();
    // Shift, Ctrl, Alt or Super: not typing yet, but it changes what every
    // other key does, those of Omargo included.
    void modifier();

private:
    void apply();
    // The same when it was lost, or has to know more, while something is at work.
    void renew();

    Hyprland *m_hyprland;
    Watch m_watching = Nothing;
    bool m_agreed = false;
    QTimer m_again;
    QStringList m_keyboards, m_pointers;
};
