#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QPointF>
#include <QRect>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include "types.h"

class Apps;
class Binds;
class Engine;
class Eyes;
class Hands;
class History;
class Hyprland;
class Learned;
class Providers;
class Reader;
class Settings;
class Speaker;
class Takeover;
class Voice;

// The one the user talks to. It turns a request into a turn with the AI, the
// AI's tool calls into steps, and each step past the Gate into real input; and
// it is what the panel and the overlay show.
class Assistant : public QObject {
    Q_OBJECT
    // hidden        nothing on screen but, perhaps, marks
    // ready         open, waiting for a request
    // hearing       the microphone stays open, and nothing else is going on
    // listening     one thing is being said, between startListening() and finishListening()
    // transcribing  turning speech into text
    // thinking      waiting for the AI
    // acting        doing a step
    // confirming    a question needs an answer: see confirmation
    // paused        the user took over; resume() or stop()
    // done          finished: see answer
    // problem       it didn't work: see problem
    Q_PROPERTY(QString state READ state NOTIFY stateChanged)
    // A task is under way, also while the user talks or types to add to it.
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    // Omargo hears everything that is said, until it is told to stop: see listen().
    Q_PROPERTY(bool listening READ listening NOTIFY listeningChanged)
    // Whether the panel belongs on screen. While Omargo listens, that is only
    // when there is something to read or to answer.
    Q_PROPERTY(bool shown READ shown NOTIFY shownChanged)
    // What the user asked, and what the AI says, growing as it is written.
    Q_PROPERTY(QString request READ request NOTIFY requestChanged)
    Q_PROPERTY(QString answer READ answer NOTIFY answerChanged)
    // What it is doing right now, in a few words: "Click “Save”".
    Q_PROPERTY(QString step READ step NOTIFY stepChanged)
    Q_PROPERTY(int stepCount READ stepCount NOTIFY stepChanged)
    // No sign of progress for a while: say so, rather than seem stuck.
    Q_PROPERTY(bool slow READ slow NOTIFY slowChanged)
    // {title, detail, kind, seconds, note}: seconds counts down to 0, which is a no.
    Q_PROPERTY(QVariantMap confirmation READ confirmation NOTIFY confirmationChanged)
    // {message, action}: action is "settings", "retry", "repair" or empty.
    Q_PROPERTY(QVariantMap problem READ problem NOTIFY problemChanged)

    // The companion: where Omargo's pointer is in the global layout, and
    // whether to draw it.
    Q_PROPERTY(QPointF pointer READ pointer NOTIFY pointerChanged)
    Q_PROPERTY(bool pointerVisible READ pointerVisible NOTIFY pointerVisibleChanged)
    // Drawn over the desktop: {shape, x, y, width, height, label, number}.
    Q_PROPERTY(QVariantList marks READ marks NOTIFY marksChanged)

    // The monitor the panel belongs on.
    Q_PROPERTY(QString screen READ screen NOTIFY screenChanged)
    // The panel wants the keyboard. It must let go of it before anything is
    // typed into an app.
    Q_PROPERTY(bool wantsKeyboard READ wantsKeyboard NOTIFY wantsKeyboardChanged)
    // Something is written in the panel that isn't sent yet; the panel says so.
    Q_PROPERTY(bool draft MEMBER m_draft)
    // The panel is in the way of a step: let clicks through for a moment.
    Q_PROPERTY(bool clickThrough READ clickThrough NOTIFY clickThroughChanged)
    // The desktop's accessibility service is down, so Omargo works from the
    // picture alone; repair() restarts it.
    Q_PROPERTY(bool needsRepair READ needsRepair NOTIFY needsRepairChanged)

public:
    struct Parts {
        Settings *settings = nullptr;
        Providers *providers = nullptr;
        Hyprland *hyprland = nullptr;
        Eyes *eyes = nullptr;
        Hands *hands = nullptr;
        Takeover *takeover = nullptr;
        Apps *apps = nullptr;
        Reader *reader = nullptr;
        Voice *voice = nullptr;
        History *history = nullptr;
        Learned *learned = nullptr;
        Binds *binds = nullptr;
        Speaker *speaker = nullptr;
        // Seconds a question stays open; no answer is a no.
        int answerWithin = 45;
    };
    explicit Assistant(const Parts &parts, QObject *parent = nullptr);
    ~Assistant() override;

    QString state() const { return m_state; }
    bool listening() const { return m_listening; }
    bool shown() const { return m_shown; }
    bool busy() const;
    QString request() const { return m_request; }
    QString answer() const { return m_answer; }
    QString step() const { return m_step; }
    int stepCount() const { return m_stepCount; }
    bool slow() const { return m_slow; }
    QVariantMap confirmation() const { return m_confirmation; }
    QVariantMap problem() const { return m_problem; }
    QPointF pointer() const { return m_pointer; }
    bool pointerVisible() const { return m_pointerVisible; }
    QVariantList marks() const { return m_marks; }
    QString screen() const { return m_screen; }
    bool wantsKeyboard() const { return m_wantsKeyboard; }
    bool clickThrough() const { return m_clickThrough; }
    bool needsRepair() const { return m_needsRepair; }

    // The shortcut went down or up. A tap starts and stops listening, or opens
    // and closes the panel, as Settings has it. Holding it down is for saying
    // one thing.
    void press(bool down);
    // Something else on screen, such as the icon in the bar, shows what Omargo
    // is doing, so the panel isn't needed for that.
    void setIndicated(bool indicated);

    // Opens the panel ready to type in, or closes it. A task that is under way goes on.
    Q_INVOKABLE void toggle();
    Q_INVOKABLE void show();
    Q_INVOKABLE void hide();
    // A new request; while a task is under way, more to go on for that one.
    Q_INVOKABLE void ask(const QString &text);
    // The user started typing: get the picture and the connection ready.
    Q_INVOKABLE void prepare();
    // Listens to all that is said from now on, or no longer.
    Q_INVOKABLE void listen(bool on);
    // For one thing to say, from the one to the other.
    Q_INVOKABLE void startListening();
    Q_INVOKABLE void finishListening();
    // Ends the task at once, whatever it is doing.
    Q_INVOKABLE void stop();
    Q_INVOKABLE void resume();
    // The answer to confirmation. Only ever from the user's own click or key, or
    // from what they say; see Private::answered() for when that counts.
    Q_INVOKABLE void confirm(bool yes);
    Q_INVOKABLE void retry();
    Q_INVOKABLE void repair();
    Q_INVOKABLE void clearMarks();
    // Forgets the conversation so far.
    Q_INVOKABLE void startOver();
    // Where the panel is, in the global layout: it is cut out of what the AI
    // sees, and gets out of the way of a click.
    Q_INVOKABLE void setPanelBox(const QRect &box);

signals:
    void stateChanged();
    void listeningChanged();
    void shownChanged();
    void requestChanged();
    void answerChanged();
    void stepChanged();
    void slowChanged();
    void confirmationChanged();
    void problemChanged();
    void pointerChanged();
    void pointerVisibleChanged();
    void marksChanged();
    void screenChanged();
    void wantsKeyboardChanged();
    void clickThroughChanged();
    void needsRepairChanged();
    // A click just happened at pointer: show a ripple.
    void pressed();
    void settingsRequested();

private:
    struct Private;
    Private *d = nullptr;

    QString m_state = "hidden";
    bool m_listening = false, m_shown = false;
    QString m_request, m_answer, m_step;
    int m_stepCount = 0;
    bool m_slow = false;
    QVariantMap m_confirmation, m_problem;
    QPointF m_pointer;
    bool m_pointerVisible = false;
    QVariantList m_marks;
    QString m_screen;
    bool m_wantsKeyboard = false, m_draft = false, m_clickThrough = false, m_needsRepair = false;
};
