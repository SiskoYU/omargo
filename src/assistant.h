#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QPointF>
#include <QRect>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include <functional>

#include "foreground.h"
#include "progress.h"
#include "types.h"

class Apps;
class Binds;
class DebugLog;
class Decider;
class Engine;
class Eyes;
class Hands;
class History;
class Hyprland;
class Learned;
class Providers;
class Reader;
class Recorder;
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
    // paused        the user took over, or said to wait; resume() or stop()
    // done          finished: see answer
    // problem       it didn't work: see problem
    Q_PROPERTY(QString state READ state NOTIFY stateChanged)
    // A task is under way, also while the user talks or types to add to it.
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    // Omargo hears everything that is said, until it is told to stop: see listen().
    Q_PROPERTY(bool listening READ listening NOTIFY listeningChanged)
    // Somebody else was being talked to for a while, so from what it hears it goes
    // only by what begins with its name, until that happens.
    Q_PROPERTY(bool nameFirst READ nameFirst NOTIFY stateChanged)
    // It is paused because the user said to wait, and not because they took over.
    Q_PROPERTY(bool toldToWait READ toldToWait NOTIFY stateChanged)
    // What is wrong with the desktop, when a task that is paused waits because of that.
    Q_PROPERTY(QString waitsFor READ waitsFor NOTIFY stateChanged)
    // Something was said while it is paused, which counts only with its name.
    Q_PROPERTY(bool missesName READ missesName NOTIFY stateChanged)
    // Whether the panel belongs on screen. While Omargo listens, that is only
    // when there is something to read or to answer, unless it is docked.
    Q_PROPERTY(bool shown READ shown NOTIFY shownChanged)
    // The panel is a strip that has its own place under the desktop's bar. It goes
    // there and leaves again only between two tasks: the windows move for it, and
    // what the AI saw would no longer be where it was.
    Q_PROPERTY(bool docked READ docked NOTIFY dockedChanged)
    // Omargo hears what is said, and nothing on the screen shows that.
    Q_PROPERTY(bool unseen READ unseen NOTIFY unseenChanged)
    // What the user asked, and what the AI says, growing as it is written.
    Q_PROPERTY(QString request READ request NOTIFY requestChanged)
    Q_PROPERTY(QString answer READ answer NOTIFY answerChanged)
    // What it is doing right now, in a few words: "Click “Save”".
    Q_PROPERTY(QString step READ step NOTIFY stepChanged)
    Q_PROPERTY(int stepCount READ stepCount NOTIFY stepChanged)
    // The one or two steps that come after it, as long as those are certain: they
    // are in the same answer of the AI. In general words, without what is typed.
    Q_PROPERTY(QStringList upcomingActions READ upcomingActions NOTIFY upcomingActionsChanged)
    // The parts of the whole task as the AI sees it, in the user's language, and which
    // of them it is at. Empty when it didn't say, and once the task is over.
    Q_PROPERTY(QStringList plan READ plan NOTIFY planChanged)
    Q_PROPERTY(int planPart READ planPart NOTIFY planChanged)
    // Of each part whether all that was done for it went as it should.
    Q_PROPERTY(QVariantList planDone READ planDone NOTIFY planChanged)
    // Something was said while it works, just now, and the AI hears of it.
    Q_PROPERTY(bool heardMore MEMBER m_heardMore NOTIFY heardMoreChanged)
    // How far it is, for a moment after they asked that. Otherwise empty.
    Q_PROPERTY(QString howFar MEMBER m_howFar NOTIFY heardMoreChanged)
    // What was done for this task so far. It is kept nowhere.
    Q_PROPERTY(Progress *progress READ progress CONSTANT)
    // No sign of progress for a while: say so, rather than seem stuck.
    Q_PROPERTY(bool slow READ slow NOTIFY slowChanged)
    // {title, detail, kind, seconds, note}: seconds counts down to 0. Nothing is
    // done without an answer, but it isn't told as a no.
    Q_PROPERTY(QVariantMap confirmation READ confirmation NOTIFY confirmationChanged)
    // {message, action}: action is "settings", "retry", "afresh", "goon", "repair" or empty.
    Q_PROPERTY(QVariantMap problem READ problem NOTIFY problemChanged)

    // The companion: Omargo's arrow, which takes the place of the pointer from the
    // first step of a task until its last. Where it is in the global layout, whether
    // to draw it, and whether it is becoming an ordinary pointer again.
    Q_PROPERTY(QPointF pointer READ pointer NOTIFY pointerChanged)
    Q_PROPERTY(bool pointerVisible READ pointerVisible NOTIFY pointerVisibleChanged)
    Q_PROPERTY(bool pointerLeaving READ pointerLeaving NOTIFY pointerLeavingChanged)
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
    // What Omargo looks out for to tell the user about, in a few words. Empty when
    // there is nothing.
    Q_PROPERTY(QString awaited READ awaited NOTIFY awaitedChanged)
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
        // Seconds a question stays open. Without an answer it isn't done.
        int answerWithin = 600;
        // Milliseconds that somebody surely still looks at the question.
        int stillLooking = 45000;
        // With nothing changing in a window for so long, what is waited for won't come up.
        int nothingMoves = 5000;
        // Whether bash waits for a key in the terminal of this process.
        std::function<bool(qint64 terminal)> atBashPrompt = Foreground::atBashPrompt;
        // The shell in it that is busy with a command.
        std::function<Foreground::Shell(qint64 terminal)> busyIn = Foreground::busy;
        // After so long at "You used the mouse or keyboard" the user has gone on without it.
        int forgottenAfter = 300000;
        // Milliseconds after an answer in which a bare "undo" is still for Omargo.
        int talkingFor = 20000;
        // Milliseconds between two looks for words that have to come up; 0 is as it suits.
        int lookEvery = 0;
        // Where all of it is written down, when the user wants that.
        DebugLog *debug = nullptr;
        Recorder *recorder = nullptr;
        // Weighs what Instant doesn't know before the AI does, if the user wants that.
        Decider *decider = nullptr;
    };
    explicit Assistant(const Parts &parts, QObject *parent = nullptr);
    // A model on the short way is asked also when only one answer is possible, to see
    // what it makes of it.
    void letModelChoose(bool always);
    ~Assistant() override;

    QString state() const { return m_state; }
    bool listening() const { return m_listening; }
    bool nameFirst() const { return m_nameFirst; }
    bool toldToWait() const { return m_toldToWait; }
    QString waitsFor() const { return m_waitsFor; }
    bool missesName() const { return m_missesName; }
    bool shown() const { return m_shown; }
    bool docked() const { return m_docked; }
    bool unseen() const { return m_unseen; }
    QStringList upcomingActions() const { return m_upcomingActions; }
    QStringList plan() const { return m_plan; }
    int planPart() const { return m_planPart; }
    QVariantList planDone() const { return m_planDone; }
    Progress *progress() { return &m_progress; }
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
    bool pointerLeaving() const { return m_pointerLeaving; }
    QVariantList marks() const { return m_marks; }
    QString screen() const { return m_screen; }
    bool wantsKeyboard() const { return m_wantsKeyboard; }
    bool clickThrough() const { return m_clickThrough; }
    bool needsRepair() const { return m_needsRepair; }
    QString awaited() const { return m_awaited; }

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
    // Takes the strip away, also while Omargo listens, until the user asks for it
    // again. Listening goes on, and so does a task: then it goes when that is over.
    Q_INVOKABLE void putAway();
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
    // Waits after the step in hand, as when the user says so.
    Q_INVOKABLE void pause();
    Q_INVOKABLE void resume();
    // The answer to confirmation. Only ever from the user's own click or key, or
    // from what they say; see Private::answered() for when that counts.
    Q_INVOKABLE void confirm(bool yes);
    Q_INVOKABLE void retry();
    Q_INVOKABLE void repair();
    Q_INVOKABLE void clearMarks();
    // Looks out for nothing any more.
    Q_INVOKABLE void stopAwaiting();
    // The graphics card was full, and this is a new Omargo.
    void saysItStartedAgain();
    // Forgets the conversation so far.
    Q_INVOKABLE void startOver();
    // Where the panel is, in the global layout: it is cut out of what the AI
    // sees, and gets out of the way of a click. Of the strip that is its line, and
    // what hangs under that.
    Q_INVOKABLE void setPanelBox(const QRect &box, const QRect &hanging = {});
    // The arrow is on the screen now, on the monitor that is there in the global
    // layout, so the ordinary pointer isn't needed.
    Q_INVOKABLE void pointerDrawn(const QRect &monitor);

signals:
    void stateChanged();
    void listeningChanged();
    void shownChanged();
    void dockedChanged();
    void unseenChanged();
    void upcomingActionsChanged();
    void planChanged();
    void heardMoreChanged();
    void requestChanged();
    void answerChanged();
    void stepChanged();
    void slowChanged();
    void confirmationChanged();
    void problemChanged();
    void pointerChanged();
    void pointerVisibleChanged();
    void pointerLeavingChanged();
    void marksChanged();
    void screenChanged();
    void wantsKeyboardChanged();
    void clickThroughChanged();
    void needsRepairChanged();
    void awaitedChanged();
    // A click just happened at pointer: show a ripple.
    void pressed();
    void settingsRequested();
    // They asked to close the window of Omargo's own that they are in.
    void ownWindowDone(const QString &title);

private:
    struct Private;
    Private *d = nullptr;

    QString m_state = "hidden";
    Progress m_progress;
    QStringList m_upcomingActions, m_plan;
    int m_planPart = 0;
    QVariantList m_planDone;
    bool m_heardMore = false;
    QString m_howFar;
    bool m_docked = false, m_unseen = false;
    bool m_listening = false, m_shown = false, m_nameFirst = false, m_toldToWait = false, m_missesName = false;
    QString m_request, m_answer, m_step, m_waitsFor;
    int m_stepCount = 0;
    bool m_slow = false;
    QVariantMap m_confirmation, m_problem;
    QPointF m_pointer;
    bool m_pointerVisible = false, m_pointerLeaving = false;
    QVariantList m_marks;
    QString m_screen, m_awaited;
    bool m_wantsKeyboard = false, m_draft = false, m_clickThrough = false, m_needsRepair = false;
};
