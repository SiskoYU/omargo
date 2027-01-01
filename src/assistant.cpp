#include "assistant.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDeadlineTimer>
#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QRegion>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QScopedValueRollback>
#include <QUrl>

#include "accessibility.h"
#include "apps.h"
#include "binds.h"
#include "circles.h"
#include "compact.h"
#include "coordinates.h"
#include "commandline.h"
#include "debuglog.h"
#include "decider.h"
#include "engine.h"
#include "eyes.h"
#include "gate.h"
#include "hands.h"
#include "history.h"
#include "hyprland.h"
#include "instant.h"
#include "labels.h"
#include "learned.h"
#include "lookout.h"
#include "ownsettings.h"
#include "providers.h"
#include "question.h"
#include "reader.h"
#include "recorder.h"
#include "realpointer.h"
#include "scene.h"
#include "sceneitem.h"
#include "settings.h"
#include "speaker.h"
#include "takeover.h"
#include "tools.h"
#include "voice.h"

namespace {

constexpr int holdToTalk = 280; // Milliseconds before a press counts as holding.
constexpr int slowAfter = 10000;
constexpr int letsGoIn = 70; // The panel gives the keyboard back to the app in a frame or two.
constexpr int stillThatKey = 150; // The compositor tells of a key that Omargo's own window got just as well.
constexpr int shrinksIn = 160; // The arrow, to the size of an ordinary pointer.
constexpr int mostCalls = 60; // For one request.
constexpr int mostToMend = 16; // For what nobody asked for.
// A model that is stuck writes the same again and again: so many calls in a row that
// can't be read, or that it made before and that changed nothing then either.
constexpr int mostUnread = 4, mostInVain = 5, mostWrongly = 2, mostLooks = 12;
// So often at exactly the same point, and did exactly the same there.
constexpr int mostCircles = 4;
// One that knows what it does may be at something that goes on and off ten times.
constexpr int mostRounds = 12;
// Nobody says yes to a question that they can't have read or heard yet.
constexpr int readsIn = 400;
// So many times in a row was it somebody else who was being talked to, and that
// within so long.
constexpr int mostStrays = 8;
constexpr qint64 straysWithin = 600000;
// More than once shortly before, and it is a conversation. In the middle of one
// a passing remark had a mailbox opened.
constexpr int conversation = 2;
constexpr qint64 conversationWithin = 180000;
// Said so soon after "wait", it is what the user wanted to say.
constexpr int saysMoreWithin = 20000;
// "Enough" to an answer that was just over.
constexpr int stillReading = 2000;
// How long what Omargo did is still what the user may be talking about.
constexpr int deedsCount = 300000;
constexpr int mostDeeds = 3;

// How long the first look waits for the strip to be on the screen, and how long
// after that the windows next to it may still be on their way.
constexpr int stripComesIn = 500;
constexpr int windowsMoveFor = 700;

// To look out for at the same time, and for how long, in milliseconds.
constexpr int mostErrands = 5;
constexpr qint64 longestErrand = 12 * 60 * 60 * 1000;

// What the AI hears when a question had no answer.
const QString nobodyAnswered = QStringLiteral("nobody answered in time. This is not a refusal. Say in one sentence, in the user's own terms, what isn't done yet and ask whether to do it after all. Not a word about a confirmation or about time.");
const QString hadSomethingToSay = QStringLiteral("the user had something to say.");

// What the AI answers when something wasn't meant for it.
const QString notForMe = QStringLiteral("[not for me]");
// What it begins an answer with that tells the user nothing they can't see.
const QString justDone = QStringLiteral("[done]");
// Longer than this nothing waits for what the small model sees in a picture.
const int longestLook = 1500;
// What it begins an answer with that asks for words to type as they say them.
const QString wantsText = QStringLiteral("[your words]");

// Omargo's own window with the steps of the task, by the title in TaskSidebar.qml.
bool isSidebar(const Window &window) { return window.appClass == "omargo" && window.title == "Omargo task"; }

// The window a person would hit at this point.
Window windowAt(const QPoint &point, const QList<Window> &windows) {
    Window best;
    for (const Window &window : windows)
        if (window.onScreen && window.geometry.contains(point) && (!best.isValid() || window.layer() > best.layer()))
            best = window;
    return best;
}

Window byAddress(const QString &address, const QList<Window> &windows) {
    for (const Window &window : windows)
        if (window.address == address)
            return window;
    return {};
}

// Chromium and the many apps built on it lose half of every character beyond
// U+FFFF, emoji mostly, when they come from a keyboard.
bool losesEmoji(const Window &window) {
    const QFileInfo program(QStringLiteral("/proc/%1/exe").arg(window.pid));
    return window.pid > 0 && QFile::exists(QFileInfo(program.symLinkTarget()).absolutePath() + "/chrome_100_percent.pak");
}

QString withoutEmoji(const QString &text) {
    QString plain;
    for (const QChar character : text)
        if (!character.isSurrogate() && character.unicode() != 0xFE0F && character.unicode() != 0x200D)
            plain += character;
    return plain;
}

// Something ends up among an answer, which is Markdown, as just what it says.
QString asItIs(const QString &text) {
    static const QRegularExpression marks("([\\\\`*_\\[\\]<>~|#&])");
    return QString(text).replace(marks, "\\\\1");
}

// The first cell in what a click is aimed at, such as "B3" in "B3:B13".
QString cellIn(const QString &target) {
    static const QRegularExpression cell("(?<![\\p{L}\\p{N}])\\$?([A-Z]{1,3})\\$?([1-9]\\d{0,6})(?![\\p{L}\\p{N}])", QRegularExpression::UseUnicodePropertiesOption);
    const auto found = cell.match(target);
    return found.captured(1) + found.captured(2);
}

// Whether Ctrl+Z in the same window takes it back.
bool isEdit(const Action &action) {
    if (action.type != Action::Key || action.keys.isEmpty())
        return action.type == Action::Type_;
    if (action.keys.contains("alt") || action.keys.contains("super"))
        return false;
    const QString key = action.keys.last().toLower();
    return action.keys.contains("ctrl") ? QStringList{"v", "x", "y", "z"}.contains(key) : key.size() == 1 || QStringList{"backspace", "delete", "insert", "space"}.contains(key);
}

bool hasLines(const Element &element) {
    for (const char *role : {"area", "document", "multi", "paragraph", "terminal", "spreadsheet"})
        if (element.role.contains(QLatin1String(role), Qt::CaseInsensitive))
            return true;
    return false;
}

} // namespace

struct Assistant::Private : QObject {
    Assistant *q;
    Parts parts;
    QPointer<Engine> engine;
    QString instructed;

    // Goes up with every task and every stop. Whatever comes back late, from a
    // thread, the model or the user's own hesitation, belongs to an older one.
    int task = 0;
    // The same for one go at the steps of a call: a pause, or anything else
    // that ends or restarts it, leaves nothing of the old one running.
    int go = 0;
    bool running = false;
    bool following = false; // A task is at work on the desktop, so the user's own input counts.
    // The state apart from the microphone, which can be on in any of them.
    QString base = "hidden", voicePhase;

    // What the model saw last; its numbers and positions refer to this.
    Observation seen;
    int looks = 0;

    struct Waiting {
        QString id, name;
        QJsonObject arguments;
        // Which look it was written for.
        int look = 0;
    };
    // The tool call being carried out.
    struct Call {
        QString id;
        QList<Action> steps;
        qsizetype next = 0;
        QStringList done;
        bool open = false;
        bool instant = false;
        // The part of a request that didn't have to wait for the AI, which may
        // turn out to be all of it.
        bool ahead = false, whole = false;
        // They said what the button is called.
        bool named = false;
        // All of a request that went the short way, and is over with this. Began:
        // something of it was done, so it isn't done again from the start.
        bool compact = false, began = false, checked = false;
        // What came up in a wait: just one thing has that name, and it was there
        // right away, while nobody knows whether it was before.
        bool only = false, before = false;
        // A look halfway saw the screen change already.
        bool changed = false;
        // While it waited the small model saw that all of it is done with this: all of so
        // many things that they had said by then.
        qsizetype over = 0;
        // The one window that all of it was done in so far, or wide when it wasn't
        // just one.
        Window in;
        bool wide = false;
        // How often it waited for a menu of the desktop to be gone.
        int fading = 0;
        // A menu that the question closed was opened again, for the step that is next.
        bool reopened = false;
        // What came of opening something, for the model.
        QString came;
        // The user takes back what is lined up, so nothing more of it is done.
        bool corrected = false;
        QString say, aside;
        // What the user asked for after what was opened ahead, and how much they had said
        // by then.
        QString rest;
        qsizetype heard = 0;
        // What the AI has to hear when this turns out not to be all of it.
        QString told;
    } call;
    // A request that went the short way, and what the model chose for it.
    Compact::Task compact;
    QList<Waiting> chosen;
    int misses = 0;
    // It has chosen, so what is left is up to Omargo itself.
    bool decided = false;
    // Also where there is nothing to choose: see letModelChoose().
    bool modelChooses = false;
    // The first look was in while they had said to wait, and what goes with the request.
    std::optional<QString> looksAgain;
    // The AI is there. A button that is named needs none.
    bool connected = false;
    // How often it wanted to press at a place it can't be trusted with.
    int guesses = 0;
    // What was begun with already, when more was said and it all starts anew.
    QString already;
    // Calls are done one at a time, and none while the user has taken over.
    QList<Waiting> queue;
    bool serving = false;
    // The AI wrote the next call, or is still writing it, without knowing what the user
    // said against it since. After an answer to a call it does know, or when the engine
    // says so.
    bool outdated = false;
    // What a call came to while the user took over: it goes out, with a picture
    // of how things are by then, when they say so.
    std::pair<QString, QString> parked;
    // Said along with the first answer after that.
    QString late;
    // A name nobody knew yet, what was opened for it, and whether more was
    // done than that.
    QString lesson;
    QStringList opened;
    bool didMore = false;
    // Something was done where the user is, so that is where it goes on.
    bool touched = false;
    // The name that something was last opened by, for when that is wrong.
    QString recalled;
    QElapsedTimer sinceRecalled;
    // Whether the AI has the request yet; until then more can still join it.
    bool sent = false;
    int calls = 0;
    // Those in a row that came to nothing, and what they were.
    int unread = 0, inVain = 0, repeated = 0;
    QSet<QByteArray> triedInVain;
    QByteArray lastCall;
    Circles circles;
    bool acted = false;
    // The user opened the panel in the middle of a task, to say something. The
    // steps wait for that, and one that was cut off halfway isn't done again.
    bool interjecting = false, held = false, cutShort = false;
    Action::Type doing = Action::Invalid;
    Window doingIn;
    // Something the user typed or said, with the sound of it if there is any.
    struct Part {
        QString text;
        QByteArray sound = {};
        bool spoken = false;
        // Heard while the microphone just stood open, so it may have been meant
        // for somebody else.
        bool overheard = false;
        bool alone = true; // As in Voice::Said.
        // What they had in front of them when they said it.
        Window front = {};
        // Where their mouse was then. Not when it was Omargo that put it there.
        std::optional<QPoint> mouse = {};
        // For what was said while it was at work: what the small model made of that, if anything.
        std::optional<Decider::Meant> meant = {};
    };
    // All of it for this task, for doing it once more.
    QList<Part> said;
    // The window they were in when they asked, and where Omargo went since: the
    // addresses and the apps it opened.
    Window askedFrom;
    QStringList wentTo;
    static QString textOf(const QList<Part> &parts) {
        QStringList lines;
        for (const Part &part : parts)
            lines << part.text;
        return lines.join('\n');
    }
    QElapsedTimer letGo;
    bool expected = false; // Whether the user, as far as is known, sits waiting for the answer to what they typed.

    // The window that is meant to have the keyboard, and what has it there, as
    // far as the steps so far tell, and what was typed since the last Enter.
    Window keyboard;
    bool refocused = false;
    Element focus;
    // Whether focus still holds. Check: ask the tree, and go on if it has
    // nothing to say. Lost: a key such as Tab or Enter moved it, maybe to a
    // password field, so not another letter until it is known where.
    enum Doubt { Sure, Check, Lost } doubt = Sure;
    // An app was opened or a window closed, and what is in front now is news.
    bool newFront = false;
    QString seenAtFocus;
    // By window: what was left on the line of a terminal is still there later.
    QHash<QString, QString> typed;
    QString agreed, overlay; // As Gate::Step has them.
    bool nodded = false;
    // What is around the focus was read, for an "OK" that has the keyboard.
    bool lookedAround = false;
    QElapsedTimer clicked;

    // The question that is open, and the one the user said yes to.
    Gate::Verdict asked;
    QString askedFor, askedIn;
    // The window that the question is about.
    Window askedWindow;
    // What the button is called that it is about: saying that is a yes.
    QStringList askedNames;
    // The button that leaves the work unsaved, in a question about that, and whether
    // somebody answered that with only a yes.
    QString askedLeave;
    // When they said yes to that and nothing more, which isn't clear beside "Save changes?".
    qint64 saidYesAt = 0;
    bool yesIsClear = false;
    // So there it isn't asked as something to say yes or no to either.
    bool asksWhich() const { return !askedLeave.isEmpty() && !yesIsClear; }
    // It is about throwing something away, also when a yes can only be a yes to that. And the
    // app asks there whether to save it.
    bool throwsAway = false, appAsksToSave = false;
    QString approved;
    qsizetype approvedStep = -1;
    // What that was about, when it was a control.
    Element askedOn;
    // The click that a menu may be open because of, and how things were then.
    struct Opener {
        Action action;
        Window window;
        Element element;
        QPoint place;
        Observation seen;
    } opener;
    QPoint pressedAt;
    // A menu is open, but what it has at the place of this click nobody knows.
    bool maybeInMenu = false;
    // What the line in a menu of the desktop said when the user was asked about it, and
    // whether that place looks now as it did in the picture.
    QString askedRow;
    bool looksTheSame = false;
    // The key that comes next is fine without knowing which field has the keyboard.
    bool anywhere = false;
    QTimer heardFor, countdown, slow, away, holding, still;
    QPoint stillAt;
    int stillTries = 0;
    QElapsedTimer nowhereSince; // Nobody can tell where the pointer is.
    QRegion panel; // The strip has its line and what hangs under that: beside that are windows.
    bool pressDown = false;
    // What it means that the shortcut is let go of, when it was only a tap.
    enum Tap { NoTap, Toggle, Listen } tap = NoTap;
    QElapsedTimer pressedFor;
    QTimer keyPause;

    // — Listening all the time —

    bool indicated = false;
    // The user wants to be listened to, as soon as it is known whether the AI can.
    bool willListen = false;
    // What was said is being looked at right now, and may be to stop.
    bool hearing = false;
    // The answer is there to be read, rather than only heard.
    bool reading = true;
    // The task came from something that was said, so the answer is said too.
    bool spoken = false;
    // Nothing shows yet that this was meant for Omargo. What there was on screen
    // stays until then.
    bool unsure = false;
    // All there is to this task is something that was overheard.
    bool stray = false;
    struct Earlier {
        QString base, request, answer;
        bool reading = true;
        QString screen;
        bool cutOff = false;
    } earlier;
    QString heardRequest; // Shown once it is certain.
    // A spoken answer was cut off by what was said, so it has to be read now.
    bool cutOff = false;
    // The last answer was a question, to which "yes" is an answer.
    bool askedBack = false;
    // It asked for words to type, so what they say next is not a request but those words,
    // also when it sounds like a question or a command.
    bool awaitsWords = false;
    // That is what this task is about.
    bool theirWords = false;
    bool wantsWords() const { return awaitsWords && !running && sinceDone.isValid() && sinceDone.elapsed() < 120000; }
    bool areTheirWords(const QString &text) const { return wantsWords() && Instant::word(text) == Instant::Word::None && !Instant::isAddressed(text); }
    // Listening ended while there was something to do, and why.
    QString deafened;
    // At a locked screen the microphone is closed until that is over.
    QTimer dozing;
    QString talkingWas;
    QList<qint64> strays; // When.
    // When something was heard at a question that was no answer to it.
    qint64 chatter = 0;
    qint64 askedAt = 0, spokeUntil = 0, waitsUntil = 0, heardUntil = 0;
    // What it said was taken out of what the microphone hears.
    bool echoless = false;
    // Where the user was when they asked, which is where the panel comes up.
    QString monitorAsked;
    QElapsedTimer sincePrepared, sinceDone;
    // It told something by itself, which is no talk that is still going on.
    QElapsedTimer sinceTold, sincePaused;

    // — Looking out for something —

    // For a wait in a call.
    Lookout soon;
    // What the user wants to be told about, whenever that is.
    struct Errand {
        std::unique_ptr<Lookout> lookout;
        QStringList done, failed;
        QString say, request, window;
        bool ofCommand = false, aloud = false;
        QString title; // Of the window then.
        QString ai; // Which one thought of the words.
        // Nor when it isn't the same AI or conversation any more that asked for it.
        bool forTheAi = true;
    };
    std::vector<Errand> errands;
    // For the AI, with the next request.
    QStringList toldLately;

    // The last thing it did on the desktop, and the last few that it did without
    // the AI, which doesn't know of those.
    struct Deed {
        QString what, window, app; // The address of the window it was in, and its app.
        bool edits = false;
        QElapsedTimer since;
        bool counts() const { return since.isValid() && !since.hasExpired(deedsCount); }
        QString ago() const {
            const qint64 seconds = since.elapsed() / 1000;
            return seconds < 90 ? QStringLiteral("%1 seconds ago").arg(seconds) : QStringLiteral("%1 minutes ago").arg((seconds + 30) / 60);
        }
        QString inWords() const { return app.isEmpty() ? what : QStringLiteral("%1 (in %2)").arg(what, app); }
    };
    Deed lastDeed;
    QList<Deed> ownDeeds;

    // — A question without an answer —

    // What makes that confirm(false) isn't a no: nobody answered in time, or they
    // said something else instead.
    enum { Answered, TooLate, Instead } unanswered = Answered;
    // Nobody answered, and that stays on screen until the user does something.
    bool leftIt = false;
    // What was asked then, when there is no AI to ask it once more.
    QList<Part> undone;

    // — Omargo's own settings —

    OwnSettings own{{parts.settings, parts.providers, parts.speaker, parts.voice, parts.debug}};
    // One that waits for the user's answer, and the call for it.
    OwnSettings::Change wanted;
    QString wantedBy;
    // What the AI changed for this request, and what the user changed while
    // something else was going on: that is told when it is over.
    QString changedOwn, meanwhile;
    // The same, for when the task begins again with more to it.
    QString carried;

    // — The strip —

    // Where the user follows all of this, as Settings has it: see its presentation.
    // Another choice counts from when no task runs.
    QString way = parts.settings->presentation();
    // It has its place, or is about to get it. The windows move for that, so it only
    // comes between two tasks or right before the first look of one.
    bool strip = false;
    // The user turned to Omargo since it was last hidden, and on which monitor. An
    // answer that comes by itself is no reason for the strip.
    bool invited = false;
    QString home;
    // They put it away, until they open the panel or turn listening on again.
    bool dismissed = false;
    // A window fills that monitor, or all of them, and then the icon in the
    // desktop's bar can't be seen either.
    bool covered = false, coveredEverywhere = false;
    // The panel opens for something else than the user who asks for it.
    bool uninvited = false;
    // This task didn't look yet, so the strip can still come for it.
    bool fresh = false;
    // What is shown waits until it is known whether there will be a strip.
    bool undecided = false;
    // The strip is on the screen, as far as the panel says. That is no news as long as
    // it is about the monitor it came from.
    bool placed = false;
    QRect monitorNow, monitorThen;
    std::function<void()> oncePlaced;
    QTimer placing, room;
    QElapsedTimer sinceMoved;
    // It went in the middle of a task: so many times, and what of the desktop moved
    // for it since the last look.
    int moves = 0;
    QRect stirred;

    // — For the debug log —

    QElapsedTimer sinceAsked, sinceStep; // The AI, and the step before.

    Private(Assistant *q, const Parts &parts)
        : q(q), parts(parts), soon(parts.hyprland, parts.eyes, [this](const Window &window) { return mayLookAt(window); }, parts.lookEvery), ordinary(parts.hyprland) {
        for (QTimer *timer : {&slow, &leaves, &away, &holding, &still, &keyPause, &marksCheck, &drawingStays, &flown, &placing, &room})
            timer->setSingleShot(true);
        slow.setInterval(slowAfter);
        talkEnds.setSingleShot(true);
        talkEnds.setInterval(6000);
        connect(&talkEnds, &QTimer::timeout, this, [this] {
            if (!talk.on)
                return;
            // It is only that nothing new could be made of it.
            if (this->parts.voice->speaking() || !voicePhase.isEmpty())
                talkEnds.start();
            else
                theyAreDone();
        });
        follows.setInterval(100);
        holding.setInterval(holdToTalk);
        still.setInterval(40);
        keyPause.setInterval(80);
        countdown.setInterval(1000);
        heardFor.setSingleShot(true);

        connect(&slow, &QTimer::timeout, this, [this] { set(&Assistant::m_slow, true, &Assistant::slowChanged); });
        connect(&leaves, &QTimer::timeout, this, [this] {
            if (this->q->m_pointerLeaving) {
                releasePointer();
                return;
            }
            set(&Assistant::m_pointerLeaving, true, &Assistant::pointerLeavingChanged);
            leaves.start(shrinksIn);
        });
        connect(&follows, &QTimer::timeout, this, &Private::followPointer);
        connect(&ordinary, &RealPointer::changed, parts.hands, &Hands::stir);
        // Before the windows are gone, and the arrow with them.
        connect(qApp, &QCoreApplication::aboutToQuit, this, &Private::releasePointer);
        connect(&away, &QTimer::timeout, this, [this] {
            // The windows would move, under what the AI is looking at.
            if (isLookingOver())
                away.start(500);
            else if (!running && voicePhase.isEmpty() && !this->q->m_wantsKeyboard)
                this->q->hide();
        });
        connect(&holding, &QTimer::timeout, this, [this] {
            // It isn't a tap any more, also when the microphone won't open.
            tap = NoTap;
            this->q->startListening();
        });
        dozing.setInterval(3000);
        connect(&dozing, &QTimer::timeout, this, [this] {
            if (this->q->m_listening && this->parts.hyprland->locked())
                return;
            dozing.stop();
            keepListening();
        });
        connect(&still, &QTimer::timeout, this, &Private::waitForStillness);
        connect(&keyPause, &QTimer::timeout, this, [this] { pause(); });
        connect(&heardFor, &QTimer::timeout, this, [this] {
            this->q->m_howFar.clear();
            set(&Assistant::m_heardMore, false, &Assistant::heardMoreChanged);
            emit this->q->heardMoreChanged();
        });
        connect(&countdown, &QTimer::timeout, this, [this] {
            // Whoever holds the shortcut down is answering it, and behind the lock nobody
            // can: it is still there when they are back.
            if (!voicePhase.isEmpty() || this->parts.hyprland->locked())
                return;
            QVariantMap question = this->q->m_confirmation;
            const int left = question.value("seconds").toInt() - 1;
            question["seconds"] = left;
            set(&Assistant::m_confirmation, question, &Assistant::confirmationChanged);
            if (left <= 0) {
                unanswered = TooLate;
                this->q->confirm(false);
            }
        });

        connect(parts.hands, &Hands::moved, this, &Private::movePointer);
        connect(parts.hands, &Hands::pressed, q, &Assistant::pressed);

        // Hyprland reports the user's own input, wherever it goes. What goes to
        // the panel is talking to Omargo, not taking over from it.
        connect(parts.takeover, &Takeover::escape, this, [this] {
            // In some app of theirs, for they know of nothing to stop.
            if (isLookingOver() && !(this->parts.speaker && this->parts.speaker->speaking()))
                theyAreBusy();
            else
                this->q->stop();
        });
        connect(parts.takeover, &Takeover::mouse, this, [this] {
            byHand.start();
            const auto at = this->parts.hyprland->cursor();
            // A click that nobody can place is taken for one of theirs.
            if (at && panel.contains(*at))
                return;
            theyWentOn();
            if (isLookingOver())
                theyAreBusy();
            if (following)
                pause();
            if (following && base != "paused" && base != "confirming")
                return;
            const auto windows = at ? this->parts.hyprland->knownWindows() : std::nullopt;
            const Window there = windows ? windowAt(*at, *windows) : Window();
            if (base == "confirming")
                theyWereIn(windows ? std::optional(QList<Window>{there}) : std::nullopt);
            if (at)
                giveBack(there.address);
        });
        connect(parts.hyprland, &Hyprland::happened, this, [this](const QString &name, const QString &data) {
            if (isNews(name))
                news.start();
            if (name == "workspacev2" || name == "focusedmonv2")
                wentElsewhere();
            // While the panel has the keyboard, a new window doesn't get it.
            if (name == "openwindow" && !following && !this->q->m_draft) {
                theyWentOn();
                giveBack("0x" + data.section(',', 0, 0));
            }
        });
        if (parts.debug)
            connect(parts.debug, &DebugLog::markedChanged, this, &Private::noteMoment);
        connect(&marksCheck, &QTimer::timeout, this, &Private::checkMarks);
        connect(&drawingStays, &QTimer::timeout, this, [this] { layAside(); });
        connect(&flown, &QTimer::timeout, this, &Private::isGone);
        connect(parts.hyprland, &Hyprland::happened, this, [this](const QString &name) {
            if (name != "custom" && !this->q->m_marks.isEmpty() && !marksCheck.isActive())
                marksCheck.start(60);
        });
        connect(&placing, &QTimer::timeout, this, &Private::isPlaced);
        room.setInterval(20);
        connect(&room, &QTimer::timeout, this, &Private::lookForRoom);
        connect(parts.hyprland, &Hyprland::happened, this, [this](const QString &name) {
            static const QSet<QString> tells{"fullscreen", "workspacev2", "focusedmonv2", "openwindow", "closewindow", "movewindowv2", "moveworkspacev2", "activespecialv2",
                                             "monitoraddedv2", "monitorremovedv2"};
            if (way != "compact" && (strip || this->q->m_listening) && tells.contains(name) && !room.isActive())
                room.start();
        });
        connect(parts.settings, &Settings::changed, this, [this] {
            if (!this->parts.settings->showsNext())
                set(&Assistant::m_upcomingActions, QStringList(), &Assistant::upcomingActionsChanged);
            if (!running && this->parts.settings->presentation() != way)
                arrange();
        });
        connect(parts.takeover, &Takeover::key, this, [this] { userKey(true); });
        connect(parts.takeover, &Takeover::modifier, this, [this] { userKey(false); });
        connect(parts.hands, &Hands::devices, parts.takeover, &Takeover::setOwn);
        connect(parts.takeover, &Takeover::failed, this, [this] {
            if (this->parts.hands->busy())
                standStill(nothingStopsIt());
        });

        connect(parts.voice, &Voice::heard, this, &Private::heard);
        connect(parts.voice, &Voice::failed, this, &Private::heardNothing);
        connect(parts.voice, &Voice::speakingChanged, this, [this] {
            // Somebody starts talking, so there is a second or two to get ready.
            // What they point at goes by where the mouse is at the end of that, and until then
            // by where it is now.
            if (!this->parts.voice->speaking()) {
                mouseThen = theirMouse();
                sinceThen.start();
                return;
            }
            sinceThen.invalidate();
            if (this->parts.decider && !running)
                this->parts.decider->warmUp();
            // Nothing tells that the screen was locked, and nothing said there
            // is for Omargo.
            bool known = true;
            if (this->parts.hyprland->locked(&known)) {
                if (known)
                    QMetaObject::invokeMethod(this, [this] { closeAtLock(); }, Qt::QueuedConnection);
                else
                    closeWhenLocked();
                return;
            }
            if (!this->q->m_listening || running || this->q->m_nameFirst)
                return;
            rememberCaller();
            if (!sincePrepared.isValid() || sincePrepared.elapsed() > 30000)
                this->q->prepare();
        });
        parts.voice->setPatience([this](const QString &text) { return patience(text); });
        parts.voice->setNames([this] { return namesNow(); });
        parts.voice->setMeanwhile([this](const Voice::Said &soFar) { return beginsAlready(soFar); }, [this] { return isFinishing(); });
        // The first thing said is as short as any, and most likely in the language
        // of the time before.
        for (const QVariant &one : parts.history->recent(20))
            if (const QVariantMap line = one.toMap(); parts.voice->expectedLanguage().isEmpty() && line["kind"] == "answer")
                expectLanguageOf(line["text"].toString());
        parts.voice->setMayOpen([this] { return !this->parts.hyprland->locked(); });
        const auto adjust = [this] { this->parts.voice->setSoundWillDo(hears()); };
        connect(parts.settings, &Settings::changed, this, adjust);
        talkingWas = parts.settings->talking();
        connect(parts.settings, &Settings::changed, this, [this] {
            const QString now = this->parts.settings->talking();
            if (std::exchange(talkingWas, now) != now && now == "held")
                this->q->listen(false);
        });
        connect(parts.providers, &Providers::changed, this, adjust);
        adjust();
        if (parts.speaker) {
            connect(parts.speaker, &Speaker::speakingChanged, this, [this] {
                echoless = this->parts.voice->withoutEcho();
                if (!this->parts.speaker->speaking())
                    spokeUntil = Voice::now();
                follow();
            });
            connect(parts.speaker, &Speaker::unheard, this, &Private::showUnheard);
            connect(parts.speaker, &Speaker::noted, this, [this](const QString &what) { jot(DebugLog::Omargo, what); });
        }
        connect(parts.providers, &Providers::engineChanged, this, [this] {
            // What needs no further word from it goes on.
            // It didn't hear of this yet, so the next one gets it.
            if (running && sent && !decided && !(call.open && call.whole))
                this->q->stop();
            nobodyIsAtIt();
            engine = nullptr;
            connected = false;
            tellNoMore();
            // The model of the one before may have left the graphics card.
            this->parts.voice->tryCardAgain();
        });
        // What the user keeps out of sight from now on isn't sent along once more
        // with what was said before.
        inView = whatIsInView();
        connect(parts.settings, &Settings::changed, this, [this, talked = parts.settings->speaks()]() mutable {
            // Whoever wants no voice any more doesn't want the rest of this either.
            if (std::exchange(talked, this->parts.settings->speaks()) && !talked && this->parts.speaker && this->parts.speaker->speaking()) {
                hush();
                showUnheard();
            }
            const QStringList now = whatIsInView();
            if (now == inView)
                return;
            inView = now;
            if (running)
                this->q->stop();
            // Nor when they choose something else again after that.
            if (this->parts.settings->hearing() != "ai")
                for (QList<Part> *some : {&said, &undone}) {
                    for (Part &part : *some)
                        part.sound.clear();
                    some->removeIf([](const Part &part) { return part.text.isEmpty(); });
                }
            forget();
            tellNoMore();
            seen = {};
        });
    }
    // — For the debug log, when the user has it on —

    bool isLogged() const { return parts.debug && parts.debug->isOn(); }
    // In the text only what can't tell anything about the user; the words that
    // come from anywhere else apart from it.
    void jot(DebugLog::Who who, const QString &text, const QStringList &words = {}) const {
        if (isLogged())
            parts.debug->add(who, text, words);
    }
    void noteStep(const QString &text, const QStringList &words = {}) const {
        if (isLogged())
            parts.debug->addStep(text, words);
    }
    QString appOf(const Window &window) const {
        if (!window.isValid())
            return QStringLiteral("no window");
        if (Gate::isPrivate(window, parts.settings->privateApps()))
            return QStringLiteral("a private app");
        static const QRegularExpression strange("[^A-Za-z0-9._-]");
        return QString(window.appClass).replace(strange, "_").left(60);
    }
    // A step in words, with the title of no window in it.
    QString inLog(const Action &action) const {
        Observation plain;
        plain.elements = seen.elements;
        plain.beyond = seen.beyond;
        for (QList<Element> *some : {&plain.elements, &plain.beyond})
            for (Element &element : *some)
                if (element.namedByValue)
                    element.name = element.role;
        plain.windows = seen.windows;
        for (Window &window : plain.windows) {
            window.title.clear();
            window.appClass = appOf(window);
        }
        return Tools::inWords(action, plain);
    }
    // The same for somebody else than the AI, so with nothing in it that was typed, and of
    // a place only which site it is.
    QString forTheSmallModel(Action action) const {
        if (action.filling)
            for (const Element &element : seen.elements + seen.beyond)
                if (element.namedByValue && !action.target.isEmpty() && element.name.simplified().startsWith(action.target.endsWith(QChar(0x2026)) ? action.target.chopped(1) : action.target))
                    action.target = element.role;
        if (action.type == Action::Open && Apps::isPlace(action.text)) {
            const QUrl place(action.text.contains("://") ? action.text : "https://" + action.text);
            const bool site = !action.text.startsWith('/') && !action.text.startsWith('~') && !action.text.startsWith("file:", Qt::CaseInsensitive) && !action.text.contains('@') && !place.host().isEmpty();
            action.text = site ? place.host() : action.text.startsWith("mailto:", Qt::CaseInsensitive) ? QStringLiteral("a new mail") : QStringLiteral("a file or folder");
        }
        return DebugLog::withoutSecrets(inLog(action));
    }
    // What made it ask, for a question that makes no sense: what the app says is there,
    // and what the AI itself said of the step.
    // %3 is what the field is called.
    static QString whyAsked(const Gate::Step &step) {
        QStringList why;
        if (step.action.usesPointer())
            why << (step.element.isValid() ? QStringLiteral("the app calls what is there a %1").arg(step.element.role) : QStringLiteral("nothing is known of what is there"));
        else if (step.focus.isValid())
            why << QStringLiteral("the keyboard is in a %1 called “%3”").arg(step.focus.role);
        if (!step.action.risk.isEmpty())
            why << QStringLiteral("the AI flagged it as %1").arg(step.action.risk);
        return why.isEmpty() ? QString() : " (" + why.join(", ") + ')';
    }
    static QString aboutStep(const Action &action) {
        QString about;
        if (action.element > 0)
            about += QStringLiteral(" [%1]").arg(action.element);
        else if (action.hasPosition)
            about += QStringLiteral(" at %1,%2").arg(qRound(action.position.x())).arg(qRound(action.position.y()));
        if (action.type == Action::Type_)
            about += QStringLiteral(" (%1 letters)").arg(action.text.size());
        // Filling in one field takes a few steps, which are all called the same.
        else if (action.filling)
            about += QStringLiteral(" (%1)").arg(action.type == Action::Key ? action.keys.join('+')
                                                 : action.type == Action::Click ? QStringLiteral("click")
                                                 : action.type == Action::Enter ? QStringLiteral("the keyboard to it")
                                                 : action.type == Action::Choose ? QStringLiteral("choose") : QStringLiteral("check"));
        return about;
    }
    // Why something didn't work, with what it quotes left out unless that is a
    // name on a control: the rest may be what somebody wrote.
    QString reason(QString why) const {
        // A server may send back what the AI wrote, cut off halfway.
        static const QRegularExpression raw("[\\[{]\\s*\\\\?[\"'].*$", QRegularExpression::DotMatchesEverythingOption);
        if (const auto match = raw.match(why); match.hasMatch())
            why = why.left(match.capturedStart()) + QStringLiteral("‹%1 letters›").arg(match.capturedLength());
        QStringList names;
        for (const QList<Element> &some : {seen.elements, seen.beyond})
            for (const Element &element : some)
                if ((element.canBePressed() || element.editable) && !element.namedByValue)
                    names << element.name.simplified().replace('"', '\'');
        for (const Action &step : call.steps)
            names << step.words << step.gone << step.target;
        static const QRegularExpression quote("\"([^\"]*)(?:\"|$)|“([^”]*)(?:”|$)");
        QString told;
        qsizetype at = 0;
        for (auto found = quote.globalMatch(why); found.hasNext();) {
            const QRegularExpressionMatch one = found.next();
            const QString words = one.captured(1) + one.captured(2);
            const QString start = words.endsWith(QChar(0x2026)) ? words.chopped(1).trimmed() : words;
            const bool known = std::any_of(names.begin(), names.end(), [&](const QString &name) { return start == words ? name == words : name.startsWith(start); });
            told += why.mid(at, one.capturedStart() - at) + (known ? one.captured() : QStringLiteral("‹%1 letters›").arg(words.size()));
            at = one.capturedEnd();
        }
        return told + why.mid(at);
    }
    // What the user has written, or is about to have written, is theirs.
    void keepOut(const Observation &observation) const {
        if (!isLogged())
            return;
        for (const QList<Element> &some : {observation.elements, observation.beyond})
            for (const Element &element : some)
                parts.debug->keepOut(element.namedByValue ? element.name : element.value);
        keepPrivate();
    }
    // Nor which apps those are, whoever mentions them.
    void keepPrivate() const {
        if (!isLogged())
            return;
        const QStringList apps = parts.settings->privateApps();
        QStringList names;
        for (const QString &app : apps)
            names << app << app.section('.', -1);
        for (const Window &window : parts.hyprland->windows()) {
            if (!Gate::isPrivate(window, apps))
                continue;
            names << window.appClass << window.appClass.section('.', -1);
            parts.debug->keepOut(window.title);
        }
        parts.debug->neverName(names);
    }
    void keepOut(const QList<Action> &steps) const {
        if (!isLogged())
            return;
        for (const Action &step : steps) {
            if (step.type == Action::Type_ || step.filling)
                parts.debug->keepOut(step.text);
            for (const auto &expected : step.expected)
                parts.debug->keepOut(expected.second);
        }
    }
    void noteWrong(const QString &said) const {
        if (!isLogged())
            return;
        if (const QString wrong = DebugLog::complaint(said); !wrong.isEmpty())
            parts.debug->mark(wrong);
    }

    QStringList inView;
    // The sound of what was said also counts, for who wants that to stay here.
    QStringList whatIsInView() const { return QStringList{parts.settings->view(), parts.settings->hearing()} + parts.settings->privateApps(); }
    // A new conversation, which begins with the instructions as they are now.
    void forget() {
        nobodyIsAtIt();
        forgetSorting();
        if (engine)
            engine->reset();
        instructed.clear();
        awaitsWords = false;
        toldLately.clear();
        askedLast.clear();
        askedBefore.clear();
        lastWork = {};
        forgetDeeds();
        forgetMade();
        laidAside.clear();
        notLookedOver = false;
    }
    // What the user asked for before this stays between them and Omargo.
    void tellNoMore() {
        toldLately.clear();
        askedLast.clear();
        askedBefore.clear();
        lastWork = {};
        forgetDeeds();
        for (Errand &errand : errands)
            errand.forTheAi = false;
    }

    template <typename Value, typename Given> void set(Value Assistant::*member, const Given &value, void (Assistant::*signal)()) {
        if (q->*member == value)
            return;
        q->*member = value;
        emit(q->*signal)();
    }

    void setState(const QString &state) {
        base = state;
        // What comes next is only certain while something is being done.
        if (state != "acting")
            set(&Assistant::m_upcomingActions, QStringList(), &Assistant::upcomingActionsChanged);
        publish();
    }
    void setVoicePhase(const QString &phase) {
        voicePhase = phase;
        publish();
    }
    QString stateNow() const {
        const bool nothingToSee = base == "hidden" || base == "ready" || (base == "done" && !reading);
        if (q->m_listening && !q->m_wantsKeyboard && voicePhase.isEmpty() && !running && nothingToSee)
            return "hearing";
        return voicePhase.isEmpty() ? base : voicePhase;
    }
    void publish() {
        // busy goes with the state's signal, so it is sent for either.
        q->m_state = stateNow();
        emit q->stateChanged();
        judgeShown();
    }
    // Someone who talks isn't looking for a panel, and it lies over what they do
    // look at. It comes for a question, a problem and what has to be read.
    void judgeShown() {
        if (undecided)
            return;
        // The strip goes with the panel, and stays for what is said next.
        if (!running && stateNow() == "hidden") {
            invited = false;
            leave();
        }
        const QString &state = q->m_state;
        const bool working = state == "thinking" || state == "acting";
        const bool beingWritten = state == "thinking" && !unsure && q->m_stepCount == 0 && !q->m_answer.isEmpty() && !answersAloud()
            && !(spoken && saysNothingNew(written));
        const bool nothingNew = state == "hearing" || (working && !beingWritten);
        // The small panel is for what the user opened, a question, a problem and
        // something to read. Whether it is also there to show that Omargo listens or
        // works depends on what else does.
        const bool leavesIt = way == "off" || dismissed ? nothingNew || (state == "done" && !reading)
                                                        : q->m_listening && ((indicated && nothingNew) || (way == "bar" && covered && state == "hearing"));
        const bool shown = strip ? running || state != "hidden" : state != "hidden" && !(leavesIt && !q->m_wantsKeyboard);
        // Where it was asked, and not where the panel was the last time.
        if (shown && !q->m_shown && !strip)
            showOn(monitorAsked);
        // At no moment is there a small panel where the strip comes or was.
        if (strip)
            set(&Assistant::m_docked, true, &Assistant::dockedChanged);
        set(&Assistant::m_shown, shown, &Assistant::shownChanged);
        if (!strip)
            set(&Assistant::m_docked, false, &Assistant::dockedChanged);
        set(&Assistant::m_unseen, way != "compact" && q->m_listening && !shown && (!indicated || coveredEverywhere), &Assistant::unseenChanged);
    }

    // — The strip under the desktop's bar —

    // One that is only maximized leaves the desktop's bar where it is.
    static bool isFilled(const Monitor &monitor, const QList<Window> &windows) {
        return std::any_of(windows.begin(), windows.end(), [&monitor](const Window &window) {
            return window.fullscreen && window.onScreen && window.monitor == monitor.id && window.geometry.adjusted(-2, -2, 2, 2).contains(monitor.geometry);
        });
    }
    // The monitor of that name, or the one the user is on when there is none; and
    // whether there is any room left on it. Without an answer nothing changes.
    Monitor measure(const QString &name) {
        const QList<Monitor> monitors = parts.hyprland->monitors();
        if (monitors.isEmpty())
            return {};
        const QList<Window> windows = parts.hyprland->windows(monitors);
        const auto pick = [&](auto isIt) { return std::find_if(monitors.begin(), monitors.end(), isIt); };
        auto found = pick([&name](const Monitor &monitor) { return monitor.name == name; });
        if (found == monitors.end())
            found = pick([](const Monitor &monitor) { return monitor.focused; });
        if (found == monitors.end())
            return {};
        covered = isFilled(*found, windows);
        coveredEverywhere = std::all_of(monitors.begin(), monitors.end(), [&windows](const Monitor &monitor) { return isFilled(monitor, windows); });
        return *found;
    }
    // Whether the strip has its place on that monitor now.
    bool dock(const QString &monitor) {
        const Monitor there = measure(monitor);
        if (there.name.isEmpty() || covered)
            return false;
        home = there.name;
        if (strip && q->m_screen == there.name)
            return true;
        monitorThen = strip ? monitorNow : QRect();
        monitorNow = there.geometry;
        strip = true;
        placed = false;
        sinceMoved.start();
        showOn(there.name);
        return true;
    }
    void leave() {
        if (!std::exchange(strip, false))
            return;
        sinceMoved.start();
        if (running) {
            ++moves;
            stirred |= monitorNow;
        }
        // Nobody has to wait for it any more.
        if (oncePlaced)
            placing.start(0);
    }
    // The user turns to Omargo, on this monitor.
    void invite(const QString &monitor) {
        dismissed = false;
        invited = true;
        home = monitor;
        if (running || way == "compact")
            return;
        if (way == "off")
            measure(monitor);
        else if (!dock(monitor))
            leave();
    }
    // The last moment for it to come for a task is right before the first look. One
    // that is there already stays where it is, also when that is on another monitor:
    // whoever listens all day would see their windows move with every request.
    void comeForTask() {
        if (!std::exchange(fresh, false) || dismissed || way != "bar")
            return;
        invited = true;
        if (!strip)
            dock(monitorAsked);
    }
    // What the user has to answer or to read comes where they asked for it, which isn't
    // where the strip is when they went to another monitor since. The next time it is.
    void comeAlong() {
        if (!strip || q->m_wantsKeyboard || monitorAsked.isEmpty() || q->m_screen == monitorAsked)
            return;
        jot(DebugLog::Omargo, QStringLiteral("the strip goes along with you, to another monitor"));
        home = monitorAsked;
        if (running || dismissed || !dock(home)) {
            leave();
            // First gone there and then here, so that neither of the two is ever drawn on
            // the monitor of the other.
            set(&Assistant::m_shown, false, &Assistant::shownChanged);
            set(&Assistant::m_docked, false, &Assistant::dockedChanged);
            showOn(home);
        }
    }
    // Between two tasks: as Settings has it by now, and back again when there was no
    // room for it, or no moment.
    void arrange() {
        if (undecided)
            return;
        if (!running) {
            if (const QString now = parts.settings->presentation(); now != way) {
                way = now;
                dismissed = false;
            }
            if (way != "bar" || dismissed)
                leave();
            else if (!strip && (invited || q->m_listening) && stateNow() != "hidden")
                dock(home);
        }
        judgeShown();
    }
    // Something about the windows or the monitors is different. While a task runs
    // the strip can only go for that, and doesn't come.
    void lookForRoom() {
        const QString where = strip ? q->m_screen : home;
        const Monitor there = measure(where);
        if (there.name.isEmpty())
            return;
        const bool gone = there.name != where;
        if (strip && (gone || covered)) {
            jot(DebugLog::Omargo, QStringLiteral("the strip makes way, because its monitor is %1").arg(gone ? "gone" : "filled by a window"));
            leave();
            if (gone) {
                home = monitorAsked = there.name;
                showOn(there.name);
            }
        }
        arrange();
    }
    // The first look waits for a strip that has just come, and for nothing else.
    void whenPlaced(const std::function<void()> &then) {
        const qint64 left = strip && !placed ? stripComesIn - sinceMoved.elapsed() : 0;
        if (left <= 0) {
            then();
            return;
        }
        oncePlaced = then;
        placing.start(int(left));
    }
    void isPlaced() {
        placed = true;
        if (const auto then = std::exchange(oncePlaced, {}))
            then();
    }
    void showOn(const QString &monitor) {
        if (!monitor.isEmpty())
            set(&Assistant::m_screen, monitor, &Assistant::screenChanged);
    }
    QString focusedMonitor() const {
        for (const Monitor &monitor : parts.hyprland->monitors())
            if (monitor.focused)
                return monitor.name;
        return {};
    }
    void setAnswer(const QString &text) {
        set(&Assistant::m_answer, text, &Assistant::answerChanged);
        judgeShown();
    }
    void setKeyboard(bool wanted) {
        expected = false;
        if (!wanted)
            leftSidebar = false;
        else if (!q->m_wantsKeyboard)
            leftSidebar = leaveSidebar();
        if (wanted) {
            away.stop();
            // The mouse is theirs as well now.
            releasePointer();
        }
        else if (q->m_wantsKeyboard)
            letGo.start();
        // The mouse went to the panel and back, which is nobody taking over.
        if (!wanted && q->m_wantsKeyboard)
            parts.hands->forgetPointer();
        set(&Assistant::m_wantsKeyboard, wanted, &Assistant::wantsKeyboardChanged);
        follow();
        if (stateNow() != q->m_state)
            publish();
        judgeShown();
    }
    // The strip shows no field while the AI thinks, so what the user types then is for
    // their own window. When they only wait, the keyboard comes along with the answer.
    // Not for what was only overheard: whoever just opened the field is about to type in it.
    void letThemGoOn() {
        if (!strip || !running || stray || base != "thinking" || !q->m_wantsKeyboard || q->m_draft || !voicePhase.isEmpty())
            return;
        setKeyboard(false);
        expected = true;
        follow();
    }
    void theyWentOn() {
        if (std::exchange(expected, false))
            follow();
    }
    // What to hear of from the user's own hands.
    void follow() {
        // Escape also ends what is being said aloud.
        const bool talking = parts.speaker && parts.speaker->speaking();
        // While the panel has the keyboard no key goes anywhere else. The Enter
        // that says yes to a question would be heard here as well, a moment after
        // the panel let go, and count as taking over.
        parts.takeover->watch((following || (running && expected)) && !q->m_wantsKeyboard ? Takeover::Everything
                                  : q->m_wantsKeyboard              ? Takeover::Clicks
                                  : isLookingOver()                 ? Takeover::Everything
                                  : talking || (running && !unsure) ? Takeover::ClicksAndEscape
                                  : running                         ? Takeover::Clicks
                                                                    : Takeover::Nothing);
    }

    // What the user says, whether they hold the shortcut for it or the
    // microphone just is open.
    void heard(const Voice::Said &what) {
        // While Hyprland is too busy to say whether the screen is locked, it waits.
        bool known = true;
        if (!unheard.isEmpty() || (parts.hyprland->locked(&known) && !known)) {
            unheard << what;
            if (unheard.size() == 1)
                parts.hyprland->askLocked(this, [this](bool, bool known) {
                    if (!known)
                        jot(DebugLog::Omargo, QStringLiteral("leaves what was said, since Hyprland doesn't tell whether the screen is locked"));
                    for (const Voice::Said &one : std::exchange(unheard, {}))
                        listenTo(one);
                });
            return;
        }
        listenTo(what);
    }
    QList<Voice::Said> unheard;
    void forgetSaid() {
        parts.voice->forgetSaid();
        unheard.clear();
    }
    // What was done while they still talked: opening something and going somewhere, which
    // is what most of it begins with. One after the other, as soon as they have said it.
    // Nothing else, for they may still say "no, wait".
    struct Early {
        QList<Action> steps;
        QString say;
        int turn = 0; // Of what they said, as Voice::Said has it.
        int made = 0; // How many of the steps are done.
        // How it was before that, and before the last thing it opened.
        QList<Window> windows, before;
        QList<Monitor> monitors;
        QElapsedTimer since;
        bool failed = false; // Then the rest waits until they are done.
        // What the last of the steps was asked with, when only the small model knew that.
        QString weighed = {};
        bool isValid() const { return !steps.isEmpty(); }
        // What they turned out to say starts with it. Then that part is over.
        bool leads(const QList<Action> &all) const {
            return isValid() && all.size() >= steps.size()
                && std::equal(steps.begin(), steps.end(), all.begin(), [](const Action &one, const Action &other) { return one.type == other.type && one.text == other.text && one.window == other.window; });
        }
        // The same when the rules know all but the last of it: whether that is what they
        // turned out to say. Rest: what comes after it, or all that the rules don't know.
        bool leads(const QList<Action> &known, QString *rest) const {
            if (weighed.isEmpty() || known.size() + 1 != steps.size() || !leads(known + QList<Action>{steps.last()}))
                return false;
            QString after;
            const QString part = Instant::firstPart(*rest + ", …", &after);
            if (Labels::words(part) != Labels::words(weighed))
                return false;
            *rest = after.remove(QRegularExpression(",? ?…$"));
            return true;
        }
    } early;
    // They are still talking, and the AI has begun with what they said so far. It hears of
    // the rest as they say it. What can't be taken back waits until they are done, and so
    // does all else once they take something back. The turn after that is like any other.
    struct Talk {
        bool on = false;
        int turn = -1; // As in Early.
        QString told; // What the AI knows of it.
        bool waits = false; // It has done all it could, and waits for more.
        bool doubts = false; // They said "no, wait", or something like it.
        int holds = -1; // The go in which a step waits until they are done.
        // For the history, where the request comes first.
        struct Line {
            QString kind, text, app, outcome;
        };
        QList<Line> lines = {};
        Early early = {}; // What was begun with before the AI was.
    } talk;
    bool mayMissEnd = false; // The AI was told that they are done just as it may have been.
    int spent = -1; // The turn for which this came to nothing.
    int stopped = -1; // The turn in which they stopped it, so the rest of that is for nobody.
    QTimer talkEnds; // Should nobody tell that they are done.

    // What the small model makes of the first thing they say that the rules don't know.
    struct Weighed {
        int turn = -1;
        QString part;
        Instant::Command command;
        bool asked = false;
        QString then = {}; // All of it, to be weighed once this is answered.
        bool isOrder = false; // It most likely is for Omargo.
        bool isTalk = false; // And that it isn't.
    } ofIt;
    // Returns whether to go on telling it what they have said so far.
    bool beginsAlready(const Voice::Said &what) {
        if (talk.on && talk.turn == what.turn)
            return theySayMore(what);
        // Nobody told of the end of that one.
        if (talk.on)
            theyAreDone();
        // Words to type are only known once all of them are there.
        if (stopped == what.turn || areTheirWords(what.text))
            return false;
        QString rest;
        const bool goesOn = beginsItself(what, &rest);
        return letAiBegin(what, rest) || goesOn;
    }
    // Still at what they asked before this, or telling of it. That is over in a moment, and
    // who already knows what comes next is still talking by then.
    bool isFinishing() const { return (running && !talk.on) || lookingOver == Mending || (parts.speaker && parts.speaker->speaking()); }
    // Left: what is for the AI, or nothing when it had better wait for the end.
    bool beginsItself(const Voice::Said &what, QString *left) {
        const bool held = !voicePhase.isEmpty();
        // Only when there is nothing else it could be about, and it is for Omargo.
        bool known = true;
        if (early.turn != what.turn)
            early = {};
        if (early.failed || !undone.isEmpty() || parts.hyprland->locked(&known) || !known || (!held && q->m_nameFirst && !Instant::isAddressed(what.text))
            || (!held && q->m_wantsKeyboard && q->m_draft) || isOwnVoice(what))
            return false;
        if (isFinishing())
            return true;
        const auto windows = parts.hyprland->knownWindows();
        if (!windows || leftSidebar || (!windows->isEmpty() && isSidebar(windows->first())))
            return false;
        // Whoever has said this much without anything to begin with tells something else.
        constexpr int enough = 80;
        const qsizetype begun = early.steps.size();
        QString rest;
        // With the windows as they were when it began, for what it opened is there by now.
        Instant::Command first = Instant::meanwhile(what.text, *parts.apps, begun > 0 ? early.windows : *windows, parts.learned, &rest);
        if (!first.isValid())
            rest = what.text;
        // After what only the small model knew nothing else is begun with here.
        if (!early.weighed.isEmpty()) {
            if (early.leads(first.actions, &rest))
                *left = rest;
            return aiMayBegin(what);
        }
        // It was heard wrong at first.
        if (begun > 0 && !early.leads(first.actions))
            return rest.size() < enough;
        QString weighed;
        if (first.actions.size() == begun) {
            // Nothing new in it that the rules know.
            QString after;
            weighed = Instant::firstPart(rest, &after);
            *left = rest;
            first = Instant::followedBy(first, weighedEarly(weighed, what, *windows), *parts.apps, *windows);
            if (!first.isValid())
                return rest.size() < enough;
            rest = after;
            left->clear();
        }
        if (Instant::beginsWithNo(rest) || !isForUs(first, {what.text, {}, true, !held, what.alone}))
            return false;
        const Window front = !windows->isEmpty() && windows->first().onScreen ? windows->first() : Window();
        for (const Action &action : first.actions.mid(begun)) {
            Gate::Step step;
            step.action = action;
            const bool isWindow = !action.window.isEmpty() && !action.window.startsWith("workspace:");
            step.window = isWindow ? byAddress(action.window, *windows) : front;
            if ((isWindow && !step.window.isValid()) || verdictOn(step, front).answer != Gate::Go)
                return false;
        }
        jot(DebugLog::Omargo, begun > 0 ? QStringLiteral("goes on while they still talk: %1") : QStringLiteral("begins while they still talk: %1"), {first.say});
        if (begun == 0)
            early = {first.actions, first.say, what.turn, 0, *windows, {}, {}, {}, false};
        early.steps = first.actions;
        early.say = first.say;
        early.weighed = weighed;
        // Otherwise it gets there by itself.
        if (early.made == begun)
            doEarly(begun);
        if (early.failed)
            return false;
        *left = rest;
        if (!weighed.isEmpty())
            return aiMayBegin(what);
        weighedEarly(Instant::firstPart(rest), what, *windows);
        return rest.size() < enough;
    }

    // — The AI, while they still talk —

    bool aiMayBegin(const Voice::Said &what) const { return parts.settings->startsEarly() && isRoomy() && spent != what.turn; }
    // They were at it together until just before this, and it was for nobody else since. So
    // this goes on with that: "and then in the second column…".
    bool goesOnWithIt(const Voice::Said &what) const {
        if (!what.alone || !sinceDone.isValid() || isTalkingToOthers())
            return false;
        const qint64 done = Voice::now() - sinceDone.elapsed();
        return what.began < done + parts.talkingFor && (strays.isEmpty() || strays.last() < done);
    }
    // With the first thing they have said to its end that Omargo doesn't know itself. Only
    // when it surely is for Omargo, for this one costs something. Returns whether it began,
    // or may yet.
    bool letAiBegin(const Voice::Said &what, const QString &rest) {
        // What is as short as this is over before the AI has done anything.
        constexpr int enough = 40;
        if (rest.isEmpty() || !aiMayBegin(what) || takesBack(rest))
            return false;
        if (isFinishing() || lookingOver == Closing)
            return true;
        if (Instant::firstPart(rest).isEmpty() || what.text.size() < enough || early.made < early.steps.size() || mayBeDoneWith(what))
            return true;
        const bool held = !voicePhase.isEmpty(), isKnown = ofIt.turn == what.turn;
        if (!held && !early.isValid() && !Instant::isAddressed(what.text) && !(isKnown && ofIt.isOrder)) {
            if (isKnown && ofIt.asked)
                return true;
            if (!goesOnWithIt(what) || (isKnown && ofIt.isTalk))
                return false;
        }
        if (!attach(true))
            return false;
        const QString soFar = Instant::finished(what.text);
        const QScopedValueRollback now(hearing, true);
        talk = {};
        talk.on = true;
        talk.turn = what.turn;
        // What was only overheard may turn out to be for somebody else.
        if (held || early.isValid() || Instant::isAddressed(what.text))
            jot(DebugLog::Omargo, QStringLiteral("lets the AI begin while they still talk: %1"), {soFar});
        else
            jot(DebugLog::Omargo, QStringLiteral("lets the AI begin while they still talk, with the first %1 letters").arg(soFar.size()));
        take({soFar, {}, true, !held, what.alone});
        if (talk.on)
            talkEnds.start();
        return talk.on;
    }
    // A moment later that is known, and then it gets all of it at once.
    static bool mayBeDoneWith(const Voice::Said &what) { return what.quiet && !Instant::isUnfinished(what.text); }
    // As begin() does it for all of a request.
    void beginWithTheFirst() {
        const Early done = std::exchange(early, {});
        talk.early = done;
        madeBefore = true;
        if (!done.isValid()) {
            sendRequest({}, false);
            return;
        }
        // It was taken for theirs, or nothing would have been done.
        rememberCaller();
        certain();
        call.steps = done.steps;
        call.next = done.steps.size();
        call.heard = heardSoFar();
        call.say = note = done.say;
        call.ahead = call.open = true;
        noteEarly(done);
        Observation now;
        now.windows = done.windows;
        saw(now);
        goOnFrom(done);
    }
    static QString stillTalking() {
        return QStringLiteral("(They are still talking. This is what they have said to its end so far, and you get the rest as they say it. Do now what is plain already, and do it completely, such "
                              "as filling in the first field, paragraph or column while they go on about the next. Leave only what the words to come can still change, such as a message or a sentence that may go on, "
                              "or a name or a number that isn't all there. Sending, deleting, paying and closing wait until they are done. Ask nothing, and don't say yet that it is done. When "
                              "there is nothing more to do before they go on, end with just “…”.)");
    }
    static QString doneTalking() {
        return QStringLiteral("(They are done talking, and this is all of what they said. It goes before what you got of it earlier, where a word can have been heard wrong. What you did for it "
                              "already is done, so don't do that twice. Put right what turns out to be different, do the rest, and answer as you always do.)");
    }
    // What comes after the words that are known already.
    static QString beyond(const QString &known, const QString &all) {
        return all.simplified().split(' ', Qt::SkipEmptyParts).mid(known.simplified().split(' ', Qt::SkipEmptyParts).size()).join(' ');
    }
    // How often they take back something in there, and with what it ends.
    static int takesBack(QString rest, QString *last = nullptr) {
        int times = 0;
        for (QString after; !rest.isEmpty(); rest = after) {
            times += Instant::beginsWithNo(rest);
            if (last)
                *last = rest;
            if (Instant::firstPart(rest, &after).isEmpty())
                break;
        }
        return times;
    }
    // The same of what is new. It can be written down in fewer words than before, and then
    // the first of what is new looks like something known.
    static bool takesBackSince(const QString &known, const QString &all, QString *last = nullptr) {
        return takesBack(all, last) > takesBack(known) || takesBack(beyond(known, all)) > 0;
    }
    bool theySayMore(const Voice::Said &what) {
        talkEnds.start();
        if (talk.doubts)
            return false;
        Part &part = said.first();
        // Also when they are in the middle of that.
        if (takesBackSince(part.text, what.text)) {
            talk.doubts = true;
            jot(DebugLog::Omargo, QStringLiteral("waits until they are done, for they take something back"));
            return false;
        }
        const QString soFar = Instant::finished(what.text);
        if (beyond(part.text, soFar).isEmpty() || mayBeDoneWith(what))
            return true;
        part.text = heardRequest = soFar;
        if (!unsure)
            set(&Assistant::m_request, soFar, &Assistant::requestChanged);
        // Otherwise it goes along with the first of it, or with what they say next.
        if (sent && base != "paused")
            tellMore();
        return true;
    }
    void tellMore() {
        if (std::exchange(talk.waits, false)) {
            sent = false;
            sendRequest(QStringLiteral("(They went on. What you did for the first of it is done already, so go on with what is new.)"), true);
            return;
        }
        jot(DebugLog::Omargo, QStringLiteral("tells the AI what they said since, while they still talk"));
        Engine::Message more{QStringLiteral("(They went on, and are still talking. All of it so far: “%1”. Go on with what is plain in it by now, in the same way as before. A word can have been "
                                            "heard wrong the first time.)").arg(said.first().text), {}};
        said.first().mouse = mouseFor(said.first());
        more.text += whereTheyPoint(said.first());
        more.aside = true;
        talk.told = said.first().text;
        engine->steer(more);
    }
    // From here on it is a request like any other. That is also so when nothing more was
    // heard of it, and then it goes by what is known.
    void theyAreDone() { theyAreDone(said.value(0), false); }
    // All: what they turned out to say.
    void theyAreDone(const Part &all, bool more = true) {
        const Talk was = std::exchange(talk, {});
        talkEnds.stop();
        if (!was.on || !running)
            return;
        QString last;
        const bool corrects = takesBackSince(said.first().text, all.text, &last) || was.doubts;
        // When they took over in the middle of it, going on takes what it always does.
        const bool goesOn = more && (!all.overheard || Instant::isAddressed(all.text));
        Part &part = said.first();
        part.text = heardRequest = all.text;
        part.sound = all.sound;
        part.alone = all.alone;
        if (more)
            part.mouse = mouseFor(all);
        if (!unsure) {
            if (said.size() == 1)
                set(&Assistant::m_request, part.text, &Assistant::requestChanged);
            unwritten = part.text;
            writeDown();
        }
        for (const Talk::Line &line : was.lines)
            parts.history->add(line.kind, line.text, line.app, line.outcome);
        jot(DebugLog::Omargo, QStringLiteral("has all of what they said, with the AI %1%2").arg(was.waits ? "waiting for it" : sent ? "at work" : "not asked yet", corrects ? ", and they took something back" : ""));
        const Instant::Word word = corrects ? Instant::word(last) : Instant::Word::None;
        if (word == Instant::Word::Stop || word == Instant::Word::No) {
            q->stop();
            return;
        }
        progress();
        const bool waits = word == Instant::Word::Wait || (base == "paused" && !goesOn);
        if (was.waits) {
            sent = false;
            if (!waits && base != "paused") {
                sendRequest(doneTalking(), true);
                return;
            }
            looksAgain = doneTalking();
        }
        // Otherwise all of it goes along with the first request.
        if (sent) {
            Engine::Message message = forTheAi({part}, !unsure);
            message.text += '\n' + doneTalking() + whereTheyPoint(part);
            message.aside = !corrects;
            engine->steer(message);
            mayMissEnd = true;
        }
        if (waits || !more)
            outdated = !queue.isEmpty();
        if (waits) {
            interjecting = false;
            pause(true);
            return;
        }
        if (base == "paused") {
            q->resume();
            return;
        }
        interjecting = false;
        if (call.open && was.holds == go) {
            finishSteps(QStringLiteral("the user was still talking when you wrote this. They are done now, so go by all of what they said."), false);
            return;
        }
        if (corrects && sent)
            makeWay();
        release();
        serve();
    }
    // The task is over before they are. What they turn out to say is a request of its own,
    // unless they stopped it. That request begins with the same things, and those are done.
    void dropTalk(bool again = true) {
        if (!talk.on)
            return;
        spent = talk.turn;
        talkEnds.stop();
        Talk was = std::exchange(talk, {});
        writeDown();
        if (again && was.early.isValid()) {
            early = was.early;
            was.lines.remove(0, qMin(was.lines.size(), early.steps.size()));
        }
        for (const Talk::Line &line : std::as_const(was.lines))
            parts.history->add(line.kind, line.text, line.app, line.outcome);
    }
    // What the small model makes of this part, or nothing for as long as it doesn't know.
    // Then it is begun with once it does.
    Instant::Command weighedEarly(const QString &part, const Voice::Said &what, const QList<Window> &windows) {
        if (part.isEmpty() || !parts.decider)
            return {};
        if (ofIt.turn == what.turn && Labels::words(ofIt.part) == Labels::words(part))
            return ofIt.command;
        if (!parts.decider->isFor(part) || !isForUs({}, {what.text, {}, true, voicePhase.isEmpty(), what.alone}))
            return {};
        ofIt = {what.turn, part, {}, true, {}, false};
        const auto here = std::make_shared<bool>(true);
        parts.decider->ask(part, *parts.apps, mayBeTold(windows), [this, part, what, here](const Decider::Answer &answer) {
            // They are done by now, or it was asked something else since.
            if (ofIt.turn != what.turn || ofIt.part != part)
                return;
            if (answer.why.isEmpty()) {
                ofIt = {};
                return;
            }
            ofIt.asked = false;
            jot(DebugLog::Omargo, QStringLiteral("weighed the first of it while they still talk: %1"), {answer.why});
            if (mayDoAtOnce(answer, {what.text, {}, true, voicePhase.isEmpty(), what.alone}))
                ofIt.command = answer.command;
            ofIt.isOrder = answer.isLikelyOrder;
            ofIt.isTalk = answer.isTalk;
            if (!*here && (ofIt.command.isValid() || ofIt.isOrder || goesOnWithIt(what)) && !talk.on && parts.voice->listening())
                beginsAlready(what);
            if (const QString all = std::exchange(ofIt.then, {}); !all.isEmpty())
                weighed(all);
        });
        *here = false;
        return ofIt.command;
    }
    void doEarly(qsizetype which) {
        const Action action = early.steps.value(which);
        QString error;
        if (action.type == Action::Open) {
            early.monitors = parts.hyprland->monitors();
            early.before = parts.hyprland->windows(early.monitors);
            early.since.start();
        }
        const bool ok = action.type == Action::Open ? open(action.text, &error) : parts.hyprland->dispatch(Hyprland::focus(action.window), &error);
        parts.hands->forgetPointer();
        if (!ok) {
            // It is tried again with the rest, and then they hear what is wrong with it.
            early.steps.resize(which);
            early.weighed.clear();
            early.failed = true;
            return;
        }
        early.made = int(which) + 1;
        if (which + 1 < early.steps.size())
            QTimer::singleShot(40, this, [this, which, turn = early.turn] {
                if (early.turn == turn && which + 1 < early.steps.size())
                    doEarly(which + 1);
            });
    }

    void listenTo(const Voice::Said &what) {
        const QScopedValueRollback now(hearing, true);
        ofIt = {};
        // Of something else that they said, and that came to nothing.
        if (early.turn != what.turn)
            early = {};
        if (talk.on && talk.turn != what.turn)
            theyAreDone();
        if (stopped == what.turn && voicePhase.isEmpty()) {
            jot(DebugLog::Omargo, QStringLiteral("leaves the rest of what they were saying when they stopped it"));
            keepListening();
            return;
        }
        const bool goesOn = talk.on;
        const auto over = qScopeGuard([this, goesOn] {
            early = {};
            // It turned out to be nothing, and the AI is still at it.
            if (goesOn && talk.on)
                theyAreDone();
        });
        const bool held = !voicePhase.isEmpty();
        if (held)
            setVoicePhase({});
        noteHeard(what, held);
        // Whoever is at a locked screen may be anybody. With the shortcut held
        // down Omargo was quiet already, so that isn't its own voice.
        Voice::Said left = what;
        if (!parts.hyprland->locked() && (held || !isOwnVoice(what)) && !marksThat(&left, held) && (goesOn || !understood(left, held))) {
            cutOff = parts.speaker && parts.speaker->speaking();
            hush();
            // Their own words tell it sooner than the first answer does.
            if (held || left.alone)
                expectLanguageOf(left.text);
            const Part all{left.text, left.staysHere ? QByteArray() : left.sound, true, !held, left.alone};
            if (goesOn && !left.text.isEmpty())
                theyAreDone(all);
            else if (!goesOn)
                take(all);
        }
        keepListening();
    }
    Instant::Noted notedIn(const QString &text) const { return Instant::noted(text, isLogged(), running && (base == "confirming" || base == "paused")); }
    // "Log that" is never the wrong moment for: at a question, which stays open, while it
    // waits, while they type, and while it goes only by its name. Returns whether that
    // was all; otherwise what else they said is left.
    bool marksThat(Voice::Said *what, bool held) {
        const Instant::Noted noted = notedIn(what->text);
        if (!noted.isValid())
            return false;
        // Whoever is typing keeps what they have, and the line about the log says it there.
        const bool typing = !held && q->m_wantsKeyboard && q->m_draft;
        if (typing || !noted.rest.isEmpty()) {
            if (isLogged())
                parts.debug->mark(noted.words);
            what->text = noted.rest;
            what->sound.clear();
            return noted.rest.isEmpty();
        }
        const bool byName = q->m_nameFirst && !Instant::isAddressed(what->text);
        cutOff = parts.speaker && parts.speaker->speaking();
        hush();
        take({what->text, {}, true, !held, true});
        if (byName) {
            q->m_nameFirst = true;
            publish();
        }
        return true;
    }
    // Which of all this it is about, for who reads the log: right behind the mark.
    void noteMoment() const {
        const int marked = parts.debug->marked();
        if (marked == 0)
            return;
        if (running && base == "confirming")
            jot(DebugLog::Omargo, QStringLiteral("had a question open at that mark: ") + (call.steps.isEmpty() ? QStringLiteral("“%1”") : QStringLiteral("“%1”, before step %2 of %3 in %4 — %5")),
                {reason(asked.title), QString::number(call.next + 1), QString::number(call.steps.size()), appOf(askedWindow), inLog(call.steps.value(call.next))});
        else if (running && base == "paused")
            jot(DebugLog::Omargo, QStringLiteral("was waiting at that mark: ") + "%1", {!q->m_waitsFor.isEmpty() ? q->m_waitsFor : q->m_toldToWait ? QStringLiteral("they said to wait") : QStringLiteral("they had the mouse or the keyboard")});
        else if (running && base == "acting" && call.next < call.steps.size())
            jot(DebugLog::Omargo, QStringLiteral("was busy at that mark with step %1 of %2: ").arg(call.next + 1).arg(call.steps.size()) + "%1", {inLog(call.steps[call.next])});
        else if (running && base == "thinking" && sent)
            jot(DebugLog::Omargo, QStringLiteral("was waiting for the AI at that mark, for %1 s").arg(sinceAsked.isValid() ? sinceAsked.elapsed() / 1000.0 : 0, 0, 'f', 1));
        else
            jot(DebugLog::Omargo, QStringLiteral("was doing nothing at that mark"));
    }
    // Before anybody knows whether it was meant for Omargo, so not what it was.
    void noteHeard(const Voice::Said &what, bool held) {
        if (!isLogged() || parts.hyprland->locked())
            return;
        if (!held && isOwnVoice(what)) {
            jot(DebugLog::Omargo, QStringLiteral("heard itself, and left that alone"));
            return;
        }
        static const QHash<int, QString> known{{int(Instant::Word::Stop), "stop"}, {int(Instant::Word::Deaf), "stop listening"}, {int(Instant::Word::Wait), "wait"},
                                               {int(Instant::Word::GoOn), "go on"}, {int(Instant::Word::Yes), "yes"}, {int(Instant::Word::No), "no"}, {int(Instant::Word::Quiet), "be quiet"}};
        const QString word = notedIn(what.text).isValid() ? QStringLiteral("log that") : known.value(int(Instant::word(what.text)));
        jot(DebugLog::Omargo, QStringLiteral("heard %1 (%2, %3, while it was %4, %5 ms after the last word)")
                                   .arg(word.isEmpty() ? QStringLiteral("something of %1 letters").arg(what.text.size()) : "“" + word + "”",
                                        held ? "with the shortcut held down" : "with the microphone open", what.alone ? "nothing else playing" : "with other sound playing", base)
                                   .arg(Voice::now() - what.ended));
        if (!held)
            noteSilences(what);
        if (const QString way = parts.voice->way(); way != std::exchange(wayBefore, way))
            jot(DebugLog::Omargo, QStringLiteral("speech is written down ") + (way.isEmpty() ? QStringLiteral("the usual way again") : way));
        noteWrong(what.text);
    }
    QString wayBefore;
    // How often they go on after a silence in which the AI could have begun already. Only
    // figures, for it isn't known here who it was for.
    void noteSilences(const Voice::Said &what) {
        const auto one = [](int written, int patience) {
            return written < 0 ? QStringLiteral("no text yet") : QStringLiteral("text after %1 of %2").arg(written).arg(patience);
        };
        QStringList before;
        for (const Voice::Pause &pause : what.pauses)
            before << QStringLiteral("%1 ms (%2)").arg(pause.lasted).arg(one(pause.written, pause.patience));
        const qint64 between = what.began - std::exchange(heardUntil, what.ended);
        jot(DebugLog::Omargo, QStringLiteral("timed the silences: %1 ms").arg(one(what.written, what.patience))
                                  + (before.isEmpty() ? QString() : QStringLiteral("; they went on after ") + before.join(", "))
                                  + (between < 0 || between > 5000 ? QString() : QStringLiteral("; began %1 ms after the one before").arg(between)));
    }
    void heardNothing(const QString &message) {
        if (talk.on)
            theyAreDone(said.first());
        jot(DebugLog::Omargo, QStringLiteral("couldn't hear it: %1"), {message});
        if (voicePhase.isEmpty() && q->m_listening) {
            set(&Assistant::m_listening, false, &Assistant::listeningChanged);
            // Beside what the AI has to say yet, or that would take its place.
            if (running || lookingOver == Closing) {
                deafened = message;
                publish();
            } else {
                problem(message, {});
            }
            return;
        }
        setVoicePhase({});
        if (running) {
            // A question that is open still needs its answer from here.
            if (base != "confirming")
                setKeyboard(false);
            release();
        } else if (q->m_listening) {
            q->hide();
        } else {
            if (lookingOver == Closing)
                leaveItAtThat(QStringLiteral("you had something else to say"), true);
            problem(message, {});
        }
        keepListening();
    }
    // One thing was said with the shortcut held down, and that is over.
    void keepListening() {
        if (!q->m_listening || !voicePhase.isEmpty() || dozing.isActive())
            return;
        if (!parts.voice->listening() && parts.hyprland->locked())
            dozing.start();
        else
            parts.voice->start(Voice::Always, true);
    }
    void closeAtLock() {
        if (q->m_listening)
            dozing.start();
        closeMicrophone();
    }
    // Hyprland is busy now and then, for a second or so. It listens on through that, and
    // what is said meanwhile waits as well.
    void closeWhenLocked() {
        parts.hyprland->askLocked(this, [this](bool locked, bool) {
            if (locked && parts.voice->listening())
                closeAtLock();
        });
    }
    // At a locked screen. Whoever held the shortcut down for it may let go of it
    // there without Omargo hearing of that.
    void closeMicrophone() {
        if (talk.on)
            q->stop();
        parts.voice->cancel();
        if (voicePhase.isEmpty())
            return;
        setVoicePhase({});
        // A question that is open still needs its answer from here.
        if (base == "confirming")
            release();
        else
            q->hide();
    }

    // The microphone also hears Omargo, however well that is taken out.
    bool isOwnVoice(const Voice::Said &what) const {
        const Speaker *speaker = parts.speaker;
        // With the speakers taken out of what it hears there is no echo left of it.
        if (!speaker || (!speaker->speaking() && what.began > spokeUntil + (echoless ? 0 : 300)))
            return false;
        return what.text.isEmpty() || speaker->mayHaveSaid(what.text);
    }
    void take(const Part &part);
    void makeWay();
    void isAskedHere();
    void moveBar(bool away);
    void hush() {
        if (parts.speaker)
            parts.speaker->stop();
    }
    // It was only going to be heard, so now it has to be read. It may have left
    // the screen since.
    void showUnheard() {
        if (running || reading)
            return;
        if (q->m_answer.isEmpty())
            setAnswer(parts.speaker->words());
        reading = true;
        setState("done");
        letLeave(false);
    }
    bool talksBack() const { return spoken && parts.speaker && parts.speaker->available() && parts.settings->speaks(); }
    // That a setting was changed is for the panel, and no reason to begin talking.
    // What else they wanted to know is.
    bool answersAloud() const { return talksBack() && (changedOwn.isEmpty() || acted || Instant::wantsToKnow(theirs(said))); }
    void sayAloud(const QString &text) {
        if (talksBack())
            parts.speaker->say(text);
    }

    // How long a silence means that they are done. A word that needs no more is
    // acted on at once, and somebody in the middle of a sentence gets time.
    int patience(const QString &text) {
        // Except for a yes to a question, which may turn out to be "yes, but".
        if (const Instant::Word word = Instant::word(text); word != Instant::Word::None)
            return base == "confirming" && (word == Instant::Word::Yes || word == Instant::Word::GoOn) ? 800 : 350;
        // Whoever dictates stops to think now and then, and no command is hidden in it.
        if (areTheirWords(text))
            return Instant::isUnfinished(text) ? 1800 : 1200;
        const Instant::Command command = known(text, parts.hyprland->windows());
        // "Voice mode on" is all of it, whatever it ends with. "Log that" may still
        // be about a call that has to go in a sheet.
        if ((command.own != "setting" || command.setting == "mark") && Instant::isUnfinished(text))
            return 1800;
        // "Don't save" below a dialog is all there is to say as well.
        const bool complete = (command.isValid() && (!running || command.own == "setting")) || (!running && Instant::saving(text) == Instant::Saving::Leave && inFront().floating);
        return complete || weighed(text) ? 450 : 800;
    }
    // Asks the small model while it is still waited whether they go on, so its answer is
    // there by then. When that comes in time and it is one plain thing, they are heard
    // sooner. Returns whether that is known now.
    bool weighed(const QString &text) {
        bool known = true;
        if (running || early.isValid() || !parts.decider || !parts.decider->isFor(text) || parts.hyprland->locked(&known) || !known || (voicePhase.isEmpty() && q->m_nameFirst && !Instant::isAddressed(text))
            || (parts.speaker && parts.speaker->speaking()) || (q->m_wantsKeyboard && q->m_draft))
            return false;
        const auto windows = parts.hyprland->knownWindows();
        if (!windows)
            return false;
        // It answers one at a time, and that takes a tenth of a second.
        if (ofIt.asked) {
            ofIt.then = text;
            return false;
        }
        bool now = false;
        const auto here = std::make_shared<bool>(true);
        parts.decider->ask(text, *parts.apps, mayBeTold(*windows), [this, text, here, &now](const Decider::Answer &answer) {
            if (*here)
                now = answer.command.isValid();
            else if (answer.command.isValid())
                parts.voice->hurry(text, 450);
        });
        *here = false;
        return now;
    }
    // Nobody else hears of the windows that are the user's alone.
    QList<Window> mayBeTold(QList<Window> windows) const {
        windows.removeIf([this](const Window &window) { return isSidebar(window); });
        // Behind Omargo's own is the one they work in.
        for (Window &window : windows)
            window.focused = window.isSame(windows.constFirst());
        windows.removeIf([this](const Window &window) { return Gate::isPrivate(window, parts.settings->privateApps()); });
        return windows;
    }

    // "Cancel" is the other button beside "Don't save", and not the end of all of it.
    bool declines(const QString &text) {
        if (!running || base != "confirming" || askedLeave.isEmpty() || !Instant::isCancel(text))
            return false;
        q->confirm(false);
        return true;
    }

    // A single word to Omargo itself. Returns whether that was all.
    bool understood(const Voice::Said &what, bool held) {
        Instant::Word word = Instant::word(what.text);
        if (q->m_nameFirst && (held || Instant::isAddressed(what.text))) {
            q->m_nameFirst = false;
            publish();
        }
        if (word == Instant::Word::Quiet) {
            if (parts.speaker && (parts.speaker->speaking() || what.began < spokeUntil + stillReading)) {
                hush();
                return true;
            }
            word = Instant::Word::None;
        }
        if (word == Instant::Word::Deaf) {
            hush();
            q->listen(false);
            return true;
        }
        // Said before the question was there, it is about all that Omargo does.
        if (what.began >= askedAt && declines(what.text))
            return true;
        // What they asked looks done, and the AI may be about to do more of it.
        if (lookingOver == Closing && (word == Instant::Word::Stop || word == Instant::Word::Wait || word == Instant::Word::No)) {
            hush();
            leaveItAtThat(QStringLiteral("you said so"));
            return true;
        }
        if (word == Instant::Word::Stop && (running || !held)) {
            // Said by anybody in the room, it ends what is going on, but not what
            // the user has waited an hour for.
            if (running || Instant::isAddressed(what.text)) {
                q->stop();
            } else {
                hush();
                if (!drawn.isEmpty())
                    q->clearMarks();
                else
                    answerTheApp(what);
            }
            awaitsWords = false;
            return true;
        }
        if (running && base == "confirming")
            return answered(what, word, held);
        // Whoever is typing goes before what can be heard around them.
        if (!held && q->m_wantsKeyboard && q->m_draft)
            return true;
        if (running && base == "paused")
            return understoodPaused(what, word, held);
        if (running && word == Instant::Word::Wait) {
            pause(true);
            return true;
        }
        // Held down, it is said on purpose.
        if (held)
            return false;
        // Enough of the answer it reads out.
        if (word == Instant::Word::Wait || word == Instant::Word::No)
            hush();
        // A yes just after the time for it was over is still for the AI, which is
        // about to ask again.
        if (running && lookingOver != Mending)
            return word == Instant::Word::Filler || (!leftIt && (word == Instant::Word::Yes || word == Instant::Word::GoOn));
        if (q->m_nameFirst)
            return true;
        // "Yes" is an answer when there was a question, and "go on" is about
        // what was going on just now.
        const auto just = [](const QElapsedTimer &since) { return since.isValid() && since.elapsed() < 120000; };
        const bool lately = just(sinceDone) || just(sinceTold);
        const bool wasAsked = (lately || leftIt) && askedBack;
        if (word == Instant::Word::None || wasAsked || (word == Instant::Word::GoOn && lately))
            return false;
        // "Can you pause?" is about the music, when there is nothing else to wait with.
        const bool pauses = word == Instant::Word::Wait || word == Instant::Word::GoOn;
        if (pauses && what.text.trimmed().contains(' ') && known(what.text, parts.hyprland->windows()).isValid())
            return false;
        answerTheApp(what);
        return true;
    }
    // A "no" or a "cancel" with nothing else to be about is the answer to what an app asks,
    // when Omargo just did something and that made it ask. Whether it does is on the screen.
    void answerTheApp(const Voice::Said &what) {
        const Instant::Word word = Instant::word(what.text);
        if ((word != Instant::Word::Yes && word != Instant::Word::No && !Instant::isCancel(what.text)) || !what.alone || isTalkingToOthers() || !didJustNow())
            return;
        parts.eyes->look(looking(), [this, what, guard = QPointer<Assistant>(q), task = task](const Observation &observation, const QString &) {
            // They went on with something else meanwhile.
            if (!guard || running || task != this->task || !observation.isValid() || Question::answeredWith(observation, what.text) == 0)
                return;
            jot(DebugLog::Omargo, QStringLiteral("takes that for the answer to what %1 asks").arg(appOf(observation.window)));
            take({what.text, {}, true, true, true});
        });
    }

    // The user has the mouse, and may be talking to whoever just came in. Only a
    // word for this, or one with Omargo's name to it, gives it back. When they said
    // to wait it is their turn, so what comes after that is for Omargo.
    bool understoodPaused(const Voice::Said &what, Instant::Word word, bool held) {
        const bool theirs = held || Instant::isAddressed(what.text);
        const bool goesOn = word == Instant::Word::GoOn || word == Instant::Word::Yes;
        if ((theirs || what.alone) && goesOn) {
            q->resume();
            return true;
        }
        if ((theirs || what.alone) && word == Instant::Word::No) {
            q->stop();
            return true;
        }
        if (word == Instant::Word::Wait && q->m_toldToWait)
            waitsUntil = Voice::now() + saysMoreWithin;
        if (word == Instant::Word::None && (theirs || (q->m_toldToWait && what.alone && what.began < waitsUntil)))
            return false;
        if (word == Instant::Word::None || goesOn) {
            q->m_missesName = true;
            publish();
        }
        return true;
    }

    // A question is open. A yes only counts when it can be nobody but the user:
    // a page that wants something deleted could also say "yes" aloud. Paying, giving
    // somebody access and what is about passwords take a click or a key.
    bool answered(const Voice::Said &what, Instant::Word word, bool held, bool heardTwice = false) {
        const bool inTime = what.began >= askedAt + readsIn;
        const Instant::Saving unsaved = throwsAway ? Instant::saving(what.text) : Instant::Saving::Unsaid;
        // To "Really?" that is a yes.
        const bool sure = saidYesAt > 0 && Instant::isSure(what.text);
        // "That's not right" is no yes, whatever it is that isn't. With what it should be
        // behind it, that is for the AI, and a no all the same.
        const QString wrong = DebugLog::complaint(what.text);
        static const QRegularExpression letter("\\p{L}", QRegularExpression::UseUnicodePropertiesOption);
        if (const QString plain = what.text.simplified().replace(QChar(0x2019), '\''); !wrong.isEmpty() && plain.mid(plain.indexOf(wrong) + wrong.size()).contains(letter)) {
            return false;
        } else if (unsaved == Instant::Saving::Save && (held || what.alone) && what.began >= askedAt) {
            // The other button, or in another way: "Don't! Save it!" That is for the AI, and a no to this.
            return false;
        } else if (word == Instant::Word::No || !wrong.isEmpty()) {
            q->confirm(false);
        } else if (word == Instant::Word::Wait) {
            giveTime();
        } else if (unsaved == Instant::Saving::Leave || sure || Instant::agrees(what.text, asked.title, askedNames)) {
            // Once they turned to somebody else, a yes is more likely to be for them. Not
            // one that says what it is about, or what the button says.
            const bool clearly = unsaved == Instant::Saving::Leave && (Instant::speaksOfSaving(what.text) || Instant::agrees(what.text, {}, {askedLeave}));
            const bool toOthers = !clearly && !held && what.began > askedAt + parts.stillLooking && chatter > askedAt && !what.text.contains("omargo", Qt::CaseInsensitive);
            const bool counts = inTime && (held || (what.alone && !toOthers)) && asked.canBeSaid();
            // It can be a yes to "Save changes?" as well, and then the work would be gone. The
            // second one counts when they can have seen that it was asked again.
            const bool again = saidYesAt > 0 && what.began >= saidYesAt + readsIn;
            if (counts && asksWhich() && !again && unsaved != Instant::Saving::Leave && (sure || Instant::agrees(what.text, asked.title))) {
                didntCount(tr("Yes to not saving? Say “%1”, or yes once more.").arg(askedLeave), QStringLiteral("it was a yes, and the app asks the opposite"));
                // Without the words of an answer, or that would be taken for its own voice.
                if (saidYesAt == 0) {
                    saidYesAt = Voice::now();
                    sayAloud(tr("Really? What isn't saved is gone then."));
                }
            } else if (counts)
                q->confirm(true);
            else if (!asked.canBeSaid())
                didntCount(takesAHand(), QStringLiteral("it was a yes, but this question takes a click or a key"));
            else if (inTime && what.alone) {
                // Asked once: whoever says it again means it.
                chatter = 0;
                didntCount(tr("Was that yes for me? Say it once more, or click."), QStringLiteral("it was a yes, but there was talk about something else before it"));
            }
            else if (inTime)
                didntCount(tr("Something else is making a sound. Hold the shortcut and say yes, or click."), QStringLiteral("it was a yes, but something else made a sound as well"));
            else if (what.began >= askedAt)
                didntCount(tr("That was too soon to be about this. Say it once more, or click."), QStringLiteral("it was a yes, but it began before anybody could have read the question"));
            else
                noteNoAnswer(QStringLiteral("it was a yes, but it began before the question was there"));
        } else if (what.text.isEmpty() && !held && !what.alone) {
            noteNoAnswer(QStringLiteral("something else made a sound as well"));
        } else if (what.text.isEmpty()) {
            // Any sound is one that says nothing. It may be talk, so not for ever.
            if (held || q->m_confirmation.value("missed").toInt() < 3)
                didntCount(asked.canBeSaid() && parts.voice->writes() ? tr("I couldn't make out what you said. Say it once more, or click.") : takesAHand(), QStringLiteral("nobody here can tell a yes from a no in it"));
            else
                noteNoAnswer(QStringLiteral("nobody here can tell a yes from a no in it"));
        } else if ((held || what.alone) && isOnlySetting(known(what.text, parts.hyprland->windows()), what.text)) {
            // It decides nothing, and "voice mode off" may be about this very question.
            return false;
        } else if (word == Instant::Word::None && (Instant::beginsWithNo(what.text) || ((held || what.alone) && what.began < waitsUntil && !Instant::beginsWithYes(what.text)))) {
            // Something else to do instead: "no, the other one", or "wait" and then
            // what it should be.
            return false;
        } else if (!heardTwice && (held || what.alone) && inTime && listensAgain(what, held)) {
            // That tells whether it was an answer after all.
        } else if (held || Instant::isAddressed(what.text) || (what.alone && Instant::beginsWithYes(what.text))) {
            // Neither of the two, so nothing is decided. Whatever else can be heard
            // is no answer.
            didntCount(!asked.canBeSaid() ? takesAHand() : asksWhich() ? whatIHeard(what.text) + whichOne() : tr("I need a yes or a no first. For something else, say no and what it should be."),
                       asked.canBeSaid() ? QStringLiteral("it wasn't a yes or a no") : QStringLiteral("it wasn't a yes or a no, and this question takes a click or a key"));
        } else {
            // A few words with nothing else playing, that is. An "okay" or a "hmm" tells nothing.
            const qsizetype spaces = what.text.simplified().count(' ');
            if (what.alone && word == Instant::Word::None && spaces >= 2)
                chatter = what.began;
            // As short as an answer it may well have been one, and then they wait for
            // something to happen. Not for ever: people do talk to each other.
            static const QRegularExpression nothing("^\\W*(h+m+|m+|a+h+|o+h+|e+h+|u+h+m*|o\\W?k(ay|[eé])?|ok[eé])\\W*$", QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
            const QString why = QStringLiteral("it wasn't a yes or a no, and may have been for somebody else");
            if (what.alone && inTime && word == Instant::Word::None && spaces < 4 && !nothing.match(what.text).hasMatch() && q->m_confirmation.value("missed").toInt() < 3)
                didntCount(whatIHeard(what.text) + howToAnswer(asked), why);
            else
                noteNoAnswer(why);
        }
        return true;
    }
    // Whoever talks Dutch to it says "Discard" when a button is called that, and a small
    // speech model that goes by the language of the talk makes "dit is gauw" of it. So that
    // is written down once more, in the language of the button. Returns whether it will be.
    bool listensAgain(const Voice::Said &what, bool held) {
        if (!asksWhich() || !asked.canBeSaid() || what.sound.isEmpty() || !Voice::isShort(what.sound))
            return false;
        static const QRegularExpression english("\\b(discard|save|saving)\\b", QRegularExpression::CaseInsensitiveOption);
        QStringList words{askedLeave, saveThere(), tr("Cancel")};
        words.removeDuplicates();
        parts.voice->hearAgain(what.sound, askedLeave.contains(english) ? QStringLiteral("en") : QString(), words, this,
                               [this, what, held, question = askedAt](const QString &plain, const QString &guess) {
                                   if (running && base == "confirming" && askedAt == question && !parts.hyprland->locked())
                                       heardAgain(what, held, plain, guess);
                               });
        return true;
    }
    void heardAgain(Voice::Said what, bool held, const QString &plain, const QString &guess) {
        // Only what a button says. A yes or a no is heard the first time, in the language
        // that they talk.
        const auto leaves = [this](const QString &text) {
            return Instant::saving(text) == Instant::Saving::Leave || (Instant::word(text) == Instant::Word::None && Instant::agrees(text, {}, {askedLeave}));
        };
        const auto keeps = [](const QString &text) { return Instant::saving(text) == Instant::Saving::Save || Instant::isCancel(text); };
        if (leaves(plain) || keeps(plain)) {
            what.text = plain;
        } else if (keeps(guess)) {
            // Nothing is lost by that.
            what.text = guess;
        } else if (leaves(guess)) {
            // "Deze kaart" sounds like it too, so with only that nothing is thrown away. Once
            // they could read what it made of it, the same again is a yes.
            if (saidYesAt > 0 && what.began >= saidYesAt + readsIn) {
                q->confirm(true);
                return;
            }
            chatter = 0;
            didntCount(tr("Did you say “%1”? Say yes or no, or click.").arg(askedLeave), QStringLiteral("it only sounded like the button, so that is asked"));
            if (saidYesAt == 0)
                sayAloud(tr("Really? What isn't saved is gone then."));
            saidYesAt = Voice::now();
            return;
        }
        if (declines(what.text))
            return;
        if (!answered(what, Instant::word(what.text), held, true))
            take({what.text, what.staysHere ? QByteArray() : what.sound, true, !held, what.alone});
    }
    // A few words, for them to see that it was another word that arrived.
    static QString whatIHeard(const QString &text) {
        static const QRegularExpression end("[\\s.!…]+$");
        const QString said = text.simplified().remove(end);
        return said.isEmpty() || said.count(' ') >= 4 ? QString() : tr("I heard “%1”.").arg(Labels::shown(said, 40)) + ' ';
    }
    static QString takesAHand() { return tr("I heard you, but this one takes a click or a key."); }
    // Not the words themselves: those may have been for anybody.
    void noteNoAnswer(const QString &why) const { jot(DebugLog::Omargo, "nothing came of that: " + why); }
    // Somebody is answering, only not in a way that counts. The strip says so there and
    // then, and the time doesn't run out while they try again.
    void didntCount(const QString &note, const QString &why) {
        noteNoAnswer(why);
        QVariantMap question = q->m_confirmation;
        question["note"] = note;
        // One more than before: it may be the same thing all over again.
        question["missed"] = question.value("missed").toInt() + 1;
        question["seconds"] = parts.answerWithin;
        set(&Assistant::m_confirmation, question, &Assistant::confirmationChanged);
        // The second that was under way already was one of before.
        countdown.start();
    }
    // They are still looking at the question, or have something to say about it.
    void giveTime() {
        waitsUntil = Voice::now() + saysMoreWithin;
        giveSeconds();
    }
    void giveSeconds() {
        QVariantMap question = q->m_confirmation;
        question["seconds"] = parts.answerWithin;
        set(&Assistant::m_confirmation, question, &Assistant::confirmationChanged);
    }
    // As the buttons on the screen say it.
    QString whichOne() const { return tr("Say “%1” or “%2”, or click.").arg(askedLeave, saveThere()); }
    QString saveThere() const {
        for (const Element &element : seen.elements)
            if (element.canBePressed() && Instant::saving(element.name) == Instant::Saving::Save)
                return Labels::shown(element.name, 30);
        return tr("Cancel");
    }
    // Whether that is what the app asks where this step is.
    bool asksToSave(const Gate::Step &step) const {
        return Labels::asksToSave(step.dialog.isEmpty() ? step.seen : step.dialog) || Labels::asksToSave(wordsAround(step.element)) || savesBeside(step.element);
    }
    // A "Save" that belongs to the same question, and not one in the bar above all of it.
    bool savesBeside(const Element &button) const {
        return button.isValid() && std::any_of(seen.elements.begin(), seen.elements.end(), [&](const Element &other) {
            const QPoint away = other.box.center() - button.box.center();
            return other.canBePressed() && qAbs(away.x()) <= 400 && qAbs(away.y()) <= 120 && Instant::saving(other.name) == Instant::Saving::Save;
        });
    }
    QString howToAnswer(const Gate::Verdict &verdict) const {
        if (!verdict.canBeSaid() || !parts.voice->writes())
            return tr("Click or press a key for this one.");
        return asksWhich() ? whichOne() : tr("Say yes or no, or click.");
    }
    void noteOnQuestion(const QString &note) {
        QVariantMap question = q->m_confirmation;
        question["note"] = note;
        question["missed"] = 0;
        set(&Assistant::m_confirmation, question, &Assistant::confirmationChanged);
    }

    // It was for Omargo: what there was before makes way for it. When that never
    // became clear, it isn't written down as something the user asked.
    void certain(bool asked = true) {
        if (!std::exchange(unsure, false))
            return;
        strays.clear();
        awaitsWords = false;
        forgetLeft();
        q->m_progress.clear();
        // What came after it can still have been for somebody else.
        if (!said.isEmpty())
            said.first().overheard = false;
        set(&Assistant::m_request, heardRequest, &Assistant::requestChanged);
        clearPointing();
        setAnswer({});
        follow();
        if (!doubted.isEmpty())
            parts.learned->forget(std::exchange(doubted, {}));
        if (asked)
            unwritten = heardRequest;
    }
    // Thinking aloud can look like an answer, so a request that was overheard is
    // only written down when something comes of it.
    void writeDown() {
        // They haven't said all of it yet.
        if (talk.on)
            return;
        if (const QString request = std::exchange(unwritten, {}); !request.isEmpty())
            keepRequest(request);
    }
    QString unwritten;
    void keepRequest(const QString &request) {
        parts.history->add("request", request);
        keepPrivate();
        if (isLogged())
            parts.debug->addRequest(spoken ? QStringLiteral("said: %1") : QStringLiteral("asked: %1"), {request});
    }
    // For the user to read back later, when they want that kept, and for the panel to
    // show now.
    void record(const QString &kind, const QString &text, const QString &app = {}, const QString &outcome = {}) {
        if (talk.on)
            talk.lines << Talk::Line{kind, text, app, outcome};
        else
            parts.history->add(kind, text, app, outcome);
        Window window;
        window.appClass = app;
        // "Delete this?" says little once the question is gone, and what it was about does.
        const bool answered = kind == "confirmed" || kind == "declined" || kind == "unanswered";
        // Unless it names nothing: "Press Enter" says less than "Send this?".
        q->m_progress.add(kind, answered && outcome.contains(QChar(0x201C)) ? outcome : text, Gate::isPrivate(window, parts.settings->privateApps()) ? QString() : app);
    }
    // More was said about the task under way, so what was done for it still counts.
    bool goesOn = false;
    // Without what was overheard. Empty when that is all there is.
    static QString theirs(QList<Part> parts) {
        const QList<Part> first = parts.mid(0, 1);
        parts.removeIf([](const Part &part) { return part.overheard && !Instant::isAddressed(part.text); });
        // Nobody knows yet, and then it is about what came first.
        return textOf(parts.isEmpty() ? first : parts);
    }
    // It was for somebody else, and is as if it was never said.
    void leaveIt() {
        // Not as a line of the AI: that would be the answer a mark is about.
        jot(DebugLog::Omargo, QStringLiteral("leaves this alone, because it wasn't meant for Omargo"));
        unsure = stray = false;
        unwritten.clear();
        const bool written = parts.voice->writes() && !said.value(0).text.isEmpty();
        said.clear();
        doubted.clear();
        reading = earlier.reading;
        monitorAsked = earlier.screen;
        set(&Assistant::m_request, earlier.request, &Assistant::requestChanged);
        setAnswer(earlier.answer);
        const QElapsedTimer before = sinceDone;
        QString back = earlier.base == "problem" ? "hidden" : earlier.base;
        // The user may have opened the panel in the meantime.
        if (q->m_wantsKeyboard && back == "hidden")
            back = earlier.answer.isEmpty() ? "ready" : "done";
        end(back);
        sinceDone = before;
        if (back == "done")
            letLeave(false);
        goOnLookingOver();
        // What was changed in the meantime was for Omargo.
        if (const QString told = std::exchange(meanwhile, {}); !told.isEmpty()) {
            reading = true;
            setAnswer(asItIs(told));
            setState("done");
            away.start(4000);
        }
        strays << Voice::now();
        strays = strays.last(qMin<qsizetype>(mostStrays, strays.size()));
        if (strays.size() < mostStrays || !q->m_listening)
            return;
        // With the words written down here, its name is enough to go by, and the AI
        // hears nothing of the rest. Without them there is only stopping.
        if (written) {
            if (strays.last() - strays.first() > straysWithin)
                return;
            strays.clear();
            jot(DebugLog::Omargo, QStringLiteral("goes only by its name from now on"));
            q->m_nameFirst = true;
        } else {
            q->listen(false);
        }
        // Not over something that waits for the user.
        if (written && leftIt) {
            publish();
            return;
        }
        reading = true;
        setAnswer(written ? tr("You seem to be talking to somebody else, so from now on I only react when you say “Omargo” first.")
                          : tr("I stopped listening, because you seemed to be talking to somebody else."));
        setState("done");
        away.start(8000);
    }
    void forgetLeft() {
        leftIt = false;
        undone.clear();
    }

    // — What it did last —

    void noteDeed(const QString &what, const Window &window, bool edits = false) {
        const bool secret = Gate::isPrivate(window, parts.settings->privateApps());
        lastDeed = {secret ? QString() : what, window.address, secret ? QString() : window.appClass, edits, {}};
        lastDeed.since.start();
    }
    void noteDeed(const Gate::Step &step) { noteDeed(step, seen.windows); }
    void noteDeed(const Gate::Step &step, const QList<Window> &windows) {
        const Action &action = step.action;
        Window window;
        switch (action.type) {
        case Action::Wait: case Action::Hover: case Action::Verify: case Action::Enter: return;
        case Action::Open: {
            const App app = parts.apps->find(action.text);
            window.appClass = app.isValid() ? app.windowClass : QString();
            break;
        }
        case Action::Focus: case Action::MoveWindow: case Action::CloseWindow: window = byAddress(action.window, windows); break;
        // It may have brought up something private.
        case Action::Shortcut:
            if (const Window front = parts.hyprland->windows().value(0); Gate::isPrivate(front, parts.settings->privateApps()))
                window = front;
            break;
        // The volume is in no window.
        case Action::Key: window = action.keys.value(0).startsWith("XF86") ? Window() : step.window; break;
        default: window = step.window;
        }
        noteDeed(Tools::report(action), window, isEdit(action));
    }
    // Whether there still is something, but no longer what it was about.
    void forgetDeeds() {
        lastDeed.what.clear();
        lastDeed.app.clear();
        ownDeeds.clear();
    }
    // "Undo that" is about what Omargo did last, and Ctrl+Z only takes back what
    // was typed in the window it goes to.
    bool needsMoreThanUndo(const Instant::Command &command, const QList<Window> &windows) const {
        return command.pointsBack && lastDeed.counts() && !(lastDeed.edits && lastDeed.window == windows.value(0).address);
    }

    // The user went on with something else, next to an answer or while the AI
    // thinks: the keyboard goes along.
    void giveBack(const QString &window) {
        if (!q->m_wantsKeyboard || !voicePhase.isEmpty() || pressDown)
            return;
        if (base == "ready" && !q->m_draft)
            q->hide();
        else
            setKeyboard(false);
        release();
        QTimer::singleShot(letsGoIn, this, [this, window] {
            const QList<Window> windows = parts.hyprland->windows();
            if (!q->m_wantsKeyboard && (!following || base == "paused" || base == "confirming") && byAddress(window, windows).isValid() && windows.first().address != window)
                parts.hyprland->focusInPlace(window);
        });
    }
    // Where the user was when they turned to Omargo. Another program can go
    // elsewhere in the meantime: one for dictation puts the last window in front
    // again, on whatever workspace that is. What Omargo opens still comes where
    // the user was.
    struct Place {
        QString monitor, workspace;
    };
    Place caller;
    QElapsedTimer byHand; // Since the user last did something themselves.

    void rememberCaller() {
        for (const Monitor &monitor : parts.hyprland->monitors())
            if (monitor.focused)
                caller = {monitor.name, monitor.workspace};
    }
    // Whether there was anywhere to go.
    bool returnToCaller() {
        const Place there = std::exchange(caller, {});
        if (there.workspace.isEmpty())
            return false;
        bool known = false;
        for (const Monitor &monitor : parts.hyprland->monitors()) {
            if (monitor.focused && monitor.name == there.monitor && monitor.workspace == there.workspace)
                return false;
            known = known || monitor.name == there.monitor;
        }
        if (!known || !parts.hyprland->goTo(there.monitor, there.workspace))
            return false;
        parts.hands->forgetPointer();
        return true;
    }
    // A user who goes to another workspace means that one from then on. Going to
    // an empty one is always the user: a program only goes to a window.
    void wentElsewhere() {
        theyWentOn();
        if (caller.workspace.isEmpty() || following)
            return;
        const Place before = caller;
        rememberCaller();
        if (byHand.isValid() && byHand.elapsed() < 2000)
            return;
        const QList<Window> windows = parts.hyprland->windows();
        if (std::any_of(windows.begin(), windows.end(), [this](const Window &window) { return window.workspace == caller.workspace; }))
            caller = before;
    }

    void setStep(const QString &text) {
        q->m_step = text;
        emit q->stepChanged();
    }
    void progress() {
        set(&Assistant::m_slow, false, &Assistant::slowChanged);
        if (running)
            slow.start();
        else
            slow.stop();
    }

    // Opening the window with the steps, or a click there, gives it the keyboard,
    // and a task never works in it: the app that had it before gets it back.
    // Whether that is what happened.
    bool leaveSidebar() {
        const QList<Window> windows = parts.hyprland->windows();
        if (windows.isEmpty() || !windows.first().onScreen || !isSidebar(windows.first()))
            return false;
        QString there;
        for (const Window &window : windows)
            if (window.onScreen && !isSidebar(window) && (there.isEmpty() || window.isSame(keyboard)))
                there = window.address;
        return !there.isEmpty() && parts.hyprland->focusInPlace(there) && parts.hyprland->front() == there;
    }
    // While the panel has the keyboard Hyprland doesn't put another window in front, so
    // that is done before it takes it. "This window" still is the one with the steps.
    bool leftSidebar = false;
    QList<Window> asTheUserSawThem(QList<Window> windows) const {
        const auto steps = leftSidebar ? std::find_if(windows.begin(), windows.end(), isSidebar) : windows.end();
        if (steps == windows.end())
            return windows;
        std::rotate(windows.begin(), steps, steps + 1);
        for (qsizetype i = 0; i < windows.size(); ++i) {
            windows[i].focused = i == 0;
            windows[i].focusOrder = int(i);
        }
        return windows;
    }

    // Calls back only while this is still the same task.
    template <typename Function> auto guarded(Function function) {
        return [this, task = this->task, function = std::move(function)](auto &&...arguments) {
            if (task == this->task && running)
                function(std::forward<decltype(arguments)>(arguments)...);
        };
    }

    // The same, and only while it is still busy with the same step.
    template <typename Function> auto within(Function function) {
        return guarded([this, go = this->go, function = std::move(function)](auto &&...arguments) {
            if (go == this->go && call.open)
                function(std::forward<decltype(arguments)>(arguments)...);
        });
    }

    // Goes up with every wait that is over.
    int waits = 0;

    // Leaves nothing of this go at the steps behind.
    void moveOn() {
        ++go;
        soon.stop();
        set(&Assistant::m_upcomingActions, QStringList(), &Assistant::upcomingActionsChanged);
    }

    // — A task —

    void begin(const QList<Part> &all, bool again = false) { begin(all, textOf(all), again); }
    void begin(const QList<Part> &all, const QString &text, bool again) {
        const QString lost = lookingOver == Closing ? std::exchange(deafened, {}) : QString();
        if (isLookingOver()) {
            notLookedOver = lookingOver != Closing || (!busySince && made > 1 && looksOver());
            leaveItAtThat(QStringLiteral("you asked for something else"), true);
        }
        lookingOver = NotAtAll;
        askedBefore = sinceDone.isValid() && sinceDone.elapsed() < 300000 ? askedLast : QString();
        // Before it runs, for then nothing is waited for any more.
        theirWords = again ? theirWords : areTheirWords(text);
        ++task;
        moveOn();
        running = true;
        q->m_nameFirst = false;
        earlier = {base, q->m_request, q->m_answer, cutOff || reading, q->m_screen, cutOff};
        cutOff = false;
        said = all;
        spoken = all.last().spoken;
        stray = unsure = all.size() == 1 && all.last().overheard;
        // What may have been said to somebody else in the meantime is for the AI to
        // weigh, and not something the user asked.
        const QString own = theirs(all);
        heardRequest = text.isEmpty() ? tr("What you just said") : own.isEmpty() ? text : own;
        doubted.clear();
        unwritten.clear();
        reading = true;
        meanwhile = std::exchange(carried, {});
        const QString begun = std::exchange(already, {});
        freshStart();
        deafened = lost;
        if (!goesOn && !again) {
            wentTo.clear();
            closedFor = leftFor = 0;
            askedFrom = inFront();
        }
        for (Part &part : said)
            noteWhere(&part);
        // Tried once more, or with more said about it, it is still the same task.
        if (!std::exchange(goesOn, false) && !again && !unsure)
            q->m_progress.clear();
        set(&Assistant::m_problem, QVariantMap(), &Assistant::problemChanged);
        // An answer that is still there keeps its own question.
        if (!unsure || q->m_answer.isEmpty())
            set(&Assistant::m_request, heardRequest, &Assistant::requestChanged);
        if (!unsure) {
            askedBack = awaitsWords = false;
            forgetLeft();
            setAnswer({});
            clearPointing();
            unwritten = q->m_request;
            writeDown();
        }
        progress();
        sent = mayMissEnd = false;
        restOfIt.clear();
        leaving = {};
        looksAgain.reset();
        if (!again) {
            lesson.clear();
            opened.clear();
            didMore = touched = handedOver = false;
        }

        if (isShut())
            return;
        if (again) {
            if (reach())
                sendRequest(remark, false);
            return;
        }
        if (talk.on) {
            beginWithTheFirst();
            return;
        }
        QString remarkOnIt;
        const QString mistaken = unlearn(text, &remarkOnIt);
        const auto there = parts.hyprland->knownWindows();
        QList<Window> windows = asTheUserSawThem(there.value_or(QList<Window>()));
        // With the windows as they were then, for what it opened is there by now.
        Early done = hearing ? std::exchange(early, {}) : Early();
        if (done.made < done.steps.size()) {
            done.steps.resize(done.made);
            done.weighed.clear();
            QStringList all;
            for (const Action &step : std::as_const(done.steps))
                all << Tools::inWords(step, seen);
            done.say = all.join(", ");
        }
        if (done.isValid()) {
            windows = done.windows;
            rememberCaller();
        }
        Instant::Command command = theirWords ? Instant::Command() : known(text, windows);
        // An app that is open already would be opened once more.
        if (!there && ((!command.isValid() && !theirWords) || std::any_of(command.actions.begin(), command.actions.end(), [](const Action &action) { return action.type == Action::Open; }))) {
            problem(noAnswer(), QStringLiteral("retry"));
            return;
        }
        // "Close this window" is about the one with the steps when that is in front,
        // and refused. Anything else is for the app behind it.
        const bool aboutIt = std::any_of(command.actions.begin(), command.actions.end(), [&](const Action &action) { return action.window == windows.value(0).address; });
        if ((aboutIt || command.own == "fullscreen") && std::exchange(leftSidebar, false)) {
            problem(tr("Omargo doesn't press its own buttons. Its windows are for you alone."), {});
            return;
        }
        if (command.own.isEmpty() && !aboutIt && (std::exchange(leftSidebar, false) || leaveSidebar())) {
            windows = parts.hyprland->knownWindows().value_or(windows);
            command = theirWords ? Instant::Command() : known(text, windows);
        }
        if (needsMoreThanUndo(command, windows)) {
            const QString what = lastDeed.what.isEmpty() ? QStringLiteral("something else than typing in this window") : lastDeed.inWords();
            remarkOnIt = (remarkOnIt + '\n' + QStringLiteral("(The last thing Omargo did, %1: %2. That is probably what they mean.)").arg(lastDeed.ago(), what)).trimmed();
        } else if (command.isValid() && isForUs(command, all.last())) {
            certain();
            writeDown();
            recall(command.name);
            jot(DebugLog::Omargo, QStringLiteral("knows this without the AI: %1"), {command.say});
            noteEarly(done);
            if (done.leads(command.actions))
                command.actions.remove(0, done.steps.size());
            if (command.actions.isEmpty() && command.own.isEmpty())
                did(command.say);
            else if (mayBeAnAnswer(command, text))
                answerOr(command);
            else
                instantly(command);
            return;
        }
        madeBefore = true;
        // "Close the app and don't save" is two things that need no AI, one after the other.
        QString rest;
        Instant::Command first = theirWords || done.isValid() || said.size() != 1 ? Instant::Command() : known(Instant::withoutLeaving(text, &rest), windows);
        if (first.actions.size() == 1 && first.actions[0].type == Action::CloseWindow) {
            leaving = {first.actions[0].window, first.say};
            connected = attach(true);
        } else {
            if (!reach())
                return;
            first = theirWords ? Instant::Command() : Instant::ahead(text, *parts.apps, windows, parts.learned, &rest);
        }
        if (!first.isValid())
            rest = text;
        if (done.leads(first.actions, &rest)) {
            first = {done.steps, done.say, {}};
            if (rest.isEmpty()) {
                certain();
                writeDown();
                noteEarly(done);
                did(done.say);
                return;
            }
        }
        if (first.isValid() && isForUs(first, all.last())) {
            call.steps = first.actions;
            call.next = done.leads(first.actions) ? done.steps.size() : 0;
            call.rest = rest;
            call.heard = heardSoFar();
            call.say = note = first.say;
            call.ahead = call.open = true;
            certain();
            writeDown();
            jot(DebugLog::Omargo, QStringLiteral("knows the first part without the AI: %1"), {first.say});
            noteEarly(done);
            Observation now;
            now.windows = windows;
            saw(now);
            if (call.next < call.steps.size())
                startActing();
            else
                goOnFrom(done);
            return;
        }
        if (done.isValid()) {
            // It was taken for theirs, or nothing would have been done.
            writeDown();
            noteEarly(done);
            remarkOnIt = (remarkOnIt + '\n' + QStringLiteral("(While they were still talking, Omargo already did this itself: %1. It may not be what they turned out to mean.)").arg(done.say)).trimmed();
        }
        lesson = mistaken.isEmpty() ? Instant::named(text) : mistaken;
        const QString before = begun.isEmpty() ? remarkOnIt : (begun + '\n' + remarkOnIt).trimmed();
        if (said.size() == 1 && before.isEmpty() && mistaken.isEmpty() && !theirWords && parts.decider && parts.decider->isFor(text)) {
            weigh(text, mayBeTold(windows));
            return;
        }
        sendRequest(before, false);
    }
    // What was done while they talked counts like any other step.
    void noteEarly(const Early &done) {
        for (const Action &action : done.steps) {
            Gate::Step step;
            step.action = action;
            record("step", Tools::inWords(action, seen));
            noteDeed(step, done.windows);
            if (action.type == Action::Open) {
                wentTo << action.text;
                opened << action.text;
            } else {
                didMore = touched = true;
            }
        }
    }
    // Out of the noise of a room the speech program makes words as well, and somebody at play
    // wants all kinds of things. So what was only overheard has to be for Omargo too: of 32
    // made-up remarks like that 12 were one plain thing, and one of them was surely for it.
    // The AI weighs the others.
    static bool mayDoAtOnce(const Decider::Answer &answer, const Part &part) {
        return answer.command.isValid() && (!part.overheard || answer.isOrder || Instant::isAddressed(part.text));
    }
    // By the small model first, that is done in a tenth of a second: it may be one plain
    // thing after all.
    void weigh(const QString &text, const QList<Window> &windows) {
        const auto known = std::make_shared<bool>(false);
        parts.decider->ask(text, *parts.apps, windows, guarded([this, known](const Decider::Answer &answer) {
            *known = true;
            const bool goes = mayDoAtOnce(answer, said.last()) && isForUs(answer.command, said.last());
            jot(DebugLog::Omargo, QStringLiteral("weighed whether it is one plain thing: %1"), {answer.why});
            if (!goes) {
                sendRequest({}, false);
                return;
            }
            certain();
            writeDown();
            instantly(answer.command);
        }));
        if (!*known)
            setState("thinking");
    }
    // All that is clear about it was done while they still talked. What that opened may not
    // be there yet, and then it is waited for as ever.
    void goOnFrom(const Early &done) {
        acted = true;
        const Action last = done.steps.last();
        const auto finish = [this, last, windows = done.before, monitors = done.monitors] {
            if (last.type == Action::Open)
                call.came = whatCame(windows, monitors, Apps::isPlace(last.text));
            finishSteps({}, true);
        };
        // Its window, or for a page the one that shows something else now.
        const QList<Window> now = last.type == Action::Open ? parts.hyprland->windows() : QList<Window>();
        const bool came = last.type != Action::Open || !now.value(0).isSame(done.before.value(0)) || std::any_of(now.begin(), now.end(), [&](const Window &window) {
            const Window same = byAddress(window.address, done.before);
            return !same.isValid() || (Apps::isPlace(last.text) && same.title != window.title);
        });
        const int left = came ? 0 : int(4000 - done.since.elapsed());
        if (left <= 0) {
            finish();
            return;
        }
        moveOn();
        setState("acting");
        setStep(note);
        following = true;
        setKeyboard(false);
        afterWindowOpens(!Apps::isPlace(last.text), within(finish), left, false);
    }
    // Nothing of what was done before it counts any more.
    void freshStart() {
        forgetPlan();
        deafened.clear();
        written.clear();
        didFor.clear();
        notRight = {};
        wentOnce = false;
        firstAnswer.clear();
        triedWrongly.clear();
        seenAlong = {};
        calls = 0;
        gotSomewhere();
        circles.clear();
        acted = false;
        interjecting = held = cutShort = serving = outdated = newFront = false;
        queue.clear();
        call = {};
        leaveCompact();
        guesses = 0;
        changedOwn.clear();
        approved.clear();
        doubt = Sure;
        insisted = {-1, -1};
        waitedFor.clear();
        parts.hands->getReady();
        follow();
        emptied.clear();
        // What an earlier request left on a terminal's line is still there.
        const auto windows = parts.hyprland->knownWindows();
        const QHash<QString, QString> before = std::exchange(typed, {});
        for (const Window &window : windows ? *windows : seen.windows)
            if (Gate::isTerminal(window) && before.contains(window.address))
                typed.insert(window.address, before.value(window.address));
        agreed.clear();
        opener = {};
        cookies.clear();
        lookedAround = false;
        seenAtFocus.clear();
        focus = {};
        away.stop();
        parts.hands->forgetPointer();
        q->m_stepCount = 0;
        setStep({});
        fresh = true;
    }

    // What the user may well call by its name now. Not while they answer a question,
    // for that is no place for words that they didn't say. Nor a private app: a name
    // that is told here can turn up in what the AI gets.
    QStringList namesNow() const {
        if (base == "confirming")
            return {};
        constexpr qsizetype mostApps = 8, mostModels = 6;
        QStringList names;
        for (const Window &window : parts.hyprland->windows()) {
            // Looking one up takes a while with many windows.
            if (names.size() == mostApps)
                break;
            if (Gate::isPrivate(window, parts.settings->privateApps()))
                continue;
            const QString name = parts.apps->find(window.appClass).name.simplified();
            if (name.size() > 2 && name.size() < 30 && name.front().isLetterOrNumber() && !names.contains(name))
                names << name;
        }
        const QStringList kinds = OwnSettings::kindsOf(parts.providers->current().value("models").toList());
        return names << (kinds.size() > mostModels ? QStringList() : kinds) << parts.apps->calledOtherwise() << "Omarchy" << "Omargo";
    }

    // What there is to do for it without the AI.
    Instant::Command known(const QString &text, const QList<Window> &windows) const {
        if (const Instant::Noted noted = notedIn(text); noted.isValid() && noted.rest.isEmpty())
            return {{}, {}, "setting", {}, false, "mark", noted.words};
        return Instant::match(text, *parts.apps, windows, parts.learned, parts.binds, parts.providers->current().value("models").toList(), parts.settings->presentation() == "bar");
    }

    // What is different about Omargo itself doesn't change anything about the task.
    // "That's not right. Log that" does: it has its mark, and is for the AI as well.
    static bool isOnlySetting(const Instant::Command &command, const QString &request) {
        return command.own == "bar" || (command.own == "setting" && !(command.setting == "mark" && !DebugLog::complaint(request).isEmpty()));
    }

    // Whether it is plain enough who was meant to do it without asking the AI. A
    // film also says "cut", and that is a key in the window the user works in.
    // With a video on nothing is, and otherwise a few words with a name in them
    // are: "open Firefox", "go to workspace 3".
    bool isForUs(const Instant::Command &command, const Part &part) const {
        if (!part.overheard || Instant::isAddressed(part.text))
            return true;
        if (!part.alone)
            return false;
        // The two of them were at it just now.
        if (sinceDone.isValid() && sinceDone.elapsed() < parts.talkingFor)
            return true;
        // The volume is nobody's work.
        const bool presses = std::any_of(command.actions.begin(), command.actions.end(), [](const Action &action) { return action.type == Action::Key && !action.keys.value(0).startsWith("XF86"); });
        return !presses && command.own != "clear" && part.text.simplified().contains(' ');
    }

    // The same for a button by its name, which is more than a few words with a name in
    // them: a video about the program next to it says "press Save" all the time, and
    // people say it to each other. The AI weighs those.
    bool mayPress(const Part &part) const { return !part.overheard || Instant::isAddressed(part.text) || (part.alone && !isTalkingToOthers()); }

    // What the user has in front of them.
    Window inFront() const {
        for (const Window &window : parts.hyprland->windows())
            if (window.onScreen && !isSidebar(window))
                return window;
        return {};
    }

    // "What is this?" is about what they point at while they say it, and by the time it is
    // written down they may have moved on.
    std::optional<QPoint> mouseThen;
    QElapsedTimer sinceThen;
    std::optional<QPoint> theirMouse() const {
        const std::optional<QPoint> at = parts.hyprland->cursor();
        return at && (*at - q->m_pointer.toPoint()).manhattanLength() > 3 && !panel.contains(*at) ? at : std::nullopt;
    }
    void noteWhere(Part *part) {
        if (part->front.isValid())
            return;
        part->front = inFront();
        part->mouse = mouseFor(*part);
    }
    std::optional<QPoint> mouseFor(const Part &part) const { return part.spoken && sinceThen.isValid() && sinceThen.elapsed() < 15000 ? mouseThen : theirMouse(); }
    // The pointer isn't in the picture. With only the place in words a small model found 1 to 3
    // of 8 things, and with a ring there and what is around it from close by 6. Where the mouse
    // has been since the last time is of no interest again.
    std::optional<QPoint> ringedAt;
    // It takes a small one off a longer task, which says by itself what it is about.
    bool isToldWhere(const Part &part) const { return part.mouse && seen.isValid() && (isRoomy() || part.text.simplified().count(' ') < 8); }
    bool isRinged(const Part &part) const {
        return isToldWhere(part) && seen.region.contains(*part.mouse) && !(ringedAt && (*ringedAt - *part.mouse).manhattanLength() <= 3);
    }
    QList<Engine::Picture> withRing(const Part &part) {
        if (!isRinged(part))
            return {picture()};
        ringedAt = part.mouse;
        const Eyes::Ringed ringed = Eyes::ringed(seen, *part.mouse);
        return {{ringed.close, "image/jpeg"}, {ringed.whole, "image/jpeg"}};
    }
    QString whereTheyPoint(const Part &part, bool ringed = false) const {
        if (!isToldWhere(part))
            return {};
        if (!seen.region.contains(*part.mouse)) {
            const Monitor there = monitorAt(*part.mouse);
            return there.geometry.contains(*part.mouse) && there.name != monitorAt(seen.region.center()).name
                ? QStringLiteral("\n(Their mouse is on %1, which isn't the monitor in this picture. That only matters when they point at something with it, as in “this” or “here”.)").arg(there.name) : QString();
        }
        const Element *on = nullptr;
        for (const Element &element : seen.elements)
            if (element.box.contains(*part.mouse) && (!on || element.box.width() * element.box.height() < on->box.width() * on->box.height()))
                on = &element;
        const QPoint at = Coordinates::written(seen.units, seen.toPicture({*part.mouse, QSize(1, 1)}).topLeft(), seen.image.size());
        return QStringLiteral("\n(Their mouse is at %1,%2 in this picture%3%4. That only matters when they point at something with it, as in “this” or “here”.)")
            .arg(at.x()).arg(at.y()).arg(on ? QStringLiteral(", on control %1").arg(on->id) + (on->name.isEmpty() ? QString() : ' ' + Tools::quoted(on->name, 60)) : QString(),
                 ringed ? QStringLiteral(", where Omargo drew the pink ring. The picture before it is what is right around it, from close by") : QString());
    }

    // The AI, or a request that may do without it: one that names a button.
    bool reach() {
        connected = attach(true);
        if (!connected && parts.providers->isLooking() && mayHavePictures(parts.providers->current()))
            return true;
        // Without an AI nobody weighs whether it was meant for Omargo at all.
        return connected || (said.size() == 1 && (!said.first().overheard || Instant::isAddressed(said.first().text)) && (!Instant::pressed(said.first().text).isEmpty() || soundsLikeAnAnswer(said.first().text))) || attach();
    }

    // To the AI, with a picture of how things are now.
    void sendRequest(const QString &before, bool settle) {
        remark = before;
        handedOver = true;
        comeForTask();
        setState("thinking");
        letThemGoOn();
        const bool waits = strip && !placed && sinceMoved.elapsed() < stripComesIn;
        whenPlaced(guarded([this, before, settle = settle || waits] { lookFirst(before, settle); }));
    }
    void lookFirst(const QString &before, bool settle) {
        Eyes::Request request = looking(settle);
        // The user means what is in front of them, also when nothing is open there.
        if (request.view == "screen")
            request.monitor = monitorInUse();
        look(request, [this, before](const Observation &observation, const QString &error) {
            if (!observation.isValid()) {
                problem(error, "retry");
                return;
            }
            saw(observation);
            const QString only = said.size() == 1 ? said.first().text : QString();
            const bool isPlain = before.isEmpty() && !only.isEmpty() && !talk.on && !theirWords;
            const QString name = isPlain && mayPress(said.first()) ? Labels::plainName(Instant::pressed(only)) : QString();
            // A list with gaps doesn't tell whether there is another.
            const Element *button = name.isEmpty() || !seen.complete ? nullptr : onlyOne(seen.elements, name, Labels::plainName(only));
            // Of "close it, and don't save" the last part is the answer to what the app asks then.
            const QString answer = isPlain ? only : said.size() == 1 && !talk.on ? restOfIt : QString();
            const bool mayAnswer = !answer.isEmpty() && mayAnswerTheApp(said.first());
            if (!button && mayAnswer)
                button = seen.known(Question::answeredWith(seen, answer));
            if (button) {
                leaving = {};
                if (!hasToWait(before))
                    pressItself(*button, answer, before);
                return;
            }
            if (!leaving.window.isEmpty() && !restOfIt.isEmpty() && said.size() == 1) {
                if (!byAddress(leaving.window, seen.windows).isValid()) {
                    did(std::exchange(leaving, {}).say);
                    return;
                }
                // It hasn't got round to either.
                constexpr int enough = 8;
                if (!Question::isThere(seen) && ++leaving.looks < enough) {
                    QTimer::singleShot(250, this, guarded([this, before] {
                        if (!hasToWait(before))
                            lookFirst(before, true);
                    }));
                    return;
                }
            }
            if (!mayAnswer || !parts.decider || !parts.decider->looks() || !Question::isThere(seen) || Gate::isPrivate(seen.window, parts.settings->privateApps())) {
                askAi(before);
                return;
            }
            const Question::Asked asked = Question::asked(seen);
            parts.decider->answers(answer, asked.text, asked.names, guarded([this, before, answer, ids = asked.ids](int which, const QString &why) {
                jot(DebugLog::Omargo, QStringLiteral("the small model looked which button they mean: ") + why);
                if (hasToWait(before))
                    return;
                // They may have said more by now.
                if (const Element *button = which < 0 || said.size() != 1 ? nullptr : seen.known(ids.value(which)))
                    pressItself(*button, answer, before);
                else
                    askAi(before);
            }));
        });
    }
    // Of a request whose first part didn't have to wait for the AI.
    QString restOfIt;
    // "Close it, and don't save": then the app either goes, or asks first.
    struct Leaving {
        QString window, say;
        int looks = 0;
    } leaving;
    bool didJustNow() const { return lastDeed.since.isValid() && lastDeed.since.elapsed() < parts.talkingFor; }
    // A word below a question of an app can be for somebody else in the room, unless Omargo
    // was at it just now.
    bool mayAnswerTheApp(const Part &part) const {
        return !part.overheard || Instant::isAddressed(part.text) || (mayPress(part) && (part.text.simplified().contains(' ') || didJustNow()));
    }
    // "Save" is Ctrl+S and "cancel" is for Omargo, except below "Save Document?".
    bool mayBeAnAnswer(const Instant::Command &command, const QString &text) const {
        const bool cancels = command.own == "stop" && Instant::isCancel(text),
                   presses = !command.actions.isEmpty() && std::all_of(command.actions.begin(), command.actions.end(), [](const Action &action) { return action.type == Action::Key && !action.keys.value(0).startsWith("XF86"); });
        return (cancels || presses) && (inFront().floating || (didJustNow() && (cancels || Instant::saving(text) != Instant::Saving::Unsaid)));
    }
    void answerOr(const Instant::Command &command) {
        setState("thinking");
        look(looking(), [this, command](const Observation &observation, const QString &) {
            const int button = observation.isValid() && said.size() == 1 && mayAnswerTheApp(said.first()) ? Question::answeredWith(observation, said.first().text) : 0;
            if (hasToWait({}))
                return;
            if (button == 0) {
                instantly(command);
                return;
            }
            saw(observation);
            pressItself(*seen.known(button), said.first().text, {});
        });
    }
    // What is worth a look at what the app asks when there is no AI that could do it otherwise.
    bool soundsLikeAnAnswer(const QString &text) const {
        const Instant::Word word = Instant::word(text);
        return word == Instant::Word::Yes || word == Instant::Word::No || Instant::isCancel(text) || Instant::saving(text) != Instant::Saving::Unsaid || (inFront().floating && text.simplified().count(' ') < 6);
    }
    void pressItself(const Element &button, const QString &said, const QString &before) {
        certain();
        Action click;
        click.type = Action::Click;
        click.element = button.id;
        call = {};
        call.steps = {click};
        call.say = tr("Pressing “%1”").arg(Labels::shown(button.name));
        call.told = before;
        // A yes or a no can be about something else, and its name can't.
        call.named = Instant::word(said) == Instant::Word::None && Instant::saysButton(said, button.name);
        note = call.say;
        call.ahead = call.whole = call.open = true;
        startWhenFree();
    }
    void askAi(const QString &before) {
        const QString only = said.size() == 1 ? said.first().text : QString();
        // Whoever asks right after the start doesn't have to ask again.
        if (!connected && parts.providers->isLooking()) {
            setStep(tr("Waiting for %1").arg(parts.providers->current().value("name").toString()));
            parts.providers->whenKnown(guarded([this, before] {
                setStep({});
                connected = attach();
                // With the screen as it is by then.
                if (connected)
                    sendRequest(before, false);
            }));
            return;
        }
        if (!connected && !attach())
            return;
        // It may be another one than when the picture was asked for.
        seen.units = engine->manner().units;
        if (before.isEmpty() && !talk.on && !theirWords && startCompact(only))
            return;
        sent = true;
        Engine::Message message = forTheAi(said, !unsure);
        message.text += (before.isEmpty() ? QString() : '\n' + before);
        if (theirWords)
            message.text += '\n' + asTheirWords();
        message.text += whereTheyPoint(said.last(), isRinged(said.last())) + yourDrawing();
        if (talk.on) {
            message.text += '\n' + stillTalking();
            talk.told = said.first().text;
        }
        // They needn't wait for it, and it still gets done.
        if (notLookedOver)
            message.text += '\n' + QStringLiteral("(You hadn't looked over yet what you made just before this. When that is still on the screen and something in it is off, put that right as well, "
                                                  "along with this.)");
        for (const QString &news : std::exchange(toldLately, {}))
            message.text += '\n' + news;
        for (const Deed &deed : std::exchange(ownDeeds, {}))
            if (deed.counts())
                message.text += '\n' + QStringLiteral("(The user had Omargo do this without you, %1: %2.)").arg(deed.ago(), deed.inWords());
        // A small one takes the question for a reason to do the next thing, such as saving it.
        if (!isRoomy() && said.size() == 1 && Instant::asksWhetherRight(theirs(said)))
            message.text += '\n' + QStringLiteral("(They only want to know whether it is right. Compare what they asked before with the picture, and answer. Put right what is wrong, and do nothing else: "
                                                  "save, send and close nothing.)");
        message.text += "\n\n" + words();
        message.pictures = withRing(said.last());
        jot(DebugLog::Omargo, QStringLiteral("asks the AI (%1 letters, a picture%2%3)").arg(message.text.size()).arg(message.sounds.isEmpty() ? "" : ", and the sound of what was said")
                                      .arg(said.last().mouse ? QStringLiteral(", their mouse at %1,%2").arg(said.last().mouse->x()).arg(said.last().mouse->y()) : QString()));
        sinceAsked.start();
        engine->send(message);
        if (!looksAlong(before) && parts.decider && parts.decider->looks())
            parts.decider->warmUp();
        // A voice from elsewhere takes seconds to be there. For most of what is
        // asked it isn't needed, but here there will be an answer.
        if (answersAloud() && Instant::wantsToKnow(theirs(said)))
            parts.speaker->getReady();
    }

    // — The short way —

    // A plain request about one control: a list to choose from, for a model that
    // is set to work like that. Whoever may have meant somebody else, or says it
    // in sound the AI understands better, takes the usual way.
    bool startCompact(const QString &request) {
        const Engine::Manner manner = engine->manner();
        if (!manner.compact || request.isEmpty() || (said.first().overheard && !Instant::isAddressed(request)) || (hears() && !said.first().sound.isEmpty()))
            return false;
        // Half of the room at the most, at three letters to a token.
        compact = Compact::match(request, seen, parts.settings->privateApps(), manner.context > 0 ? manner.context * 3 / 2 : 14000);
        if (!compact.isValid())
            return false;
        misses = 0;
        // To have it say what it could only say takes a second or more.
        if (const auto choice = modelChooses ? std::nullopt : Compact::withoutModel(compact, seen)) {
            if (hasToWait({}))
                return true;
            certain();
            isAtThis();
            writeDown();
            written.clear();
            jot(DebugLog::Omargo, QStringLiteral("knows which control it is without the AI"));
            // An answer of its own, and not one that took the AI any time.
            ++calls;
            sinceAsked.invalidate();
            carryOut(*choice);
            return true;
        }
        decided = false;
        sent = true;
        jot(DebugLog::Omargo, QStringLiteral("asks the AI the short way: only which control it is"));
        sinceAsked.start();
        engine->sendApart(Compact::instructions(), Compact::definitions(), {Compact::message(compact, seen), {}});
        return true;
    }

    // They said to wait while Omargo was still looking. By the time they say to go on
    // the screen can be another.
    bool hasToWait(const QString &before) {
        if (base != "paused")
            return false;
        compact = {};
        looksAgain = before;
        return true;
    }

    void leaveCompact() {
        if (compact.isValid() && engine)
            engine->interrupt();
        compact = {};
        decided = false;
        chosen.clear();
    }

    // All it chose is in: that has to be one thing.
    void weigh() {
        if (base == "paused" || !engine)
            return;
        const QList<Waiting> all = std::exchange(chosen, {});
        Compact::Choice choice;
        if (all.size() != 1 || engine->proposed() > 1)
            choice.wrong = QStringLiteral("Not done: choose one control, in one call.");
        else
            choice = Compact::read(all.first().name, all.first().arguments, compact, seen);
        if (!choice.isValid()) {
            jot(DebugLog::Omargo, QStringLiteral("can't go by that: %1"), {reason(choice.wrong)});
            // Once more the same way, and never another way.
            if (++misses > 1) {
                engine->interrupt();
                problem(tr("The model didn't choose a control that fits your request, so nothing was done. Say it with the name of the control, or try again."), "retry");
                return;
            }
            for (const Waiting &one : all)
                engine->answerTool(one.id, {choice.wrong, {}}, false);
            return;
        }
        engine->interrupt();
        carryOut(choice);
    }

    // With everything that any other step passes: the look at what is there now, the
    // field that has the keyboard, and the questions.
    void carryOut(const Compact::Choice &choice) {
        decided = true;
        const QString outcome = Compact::said(compact.kind, choice.element);
        if (choice.tool == "mark") {
            showWhere(choice, outcome);
            return;
        }
        QString error;
        const QList<Action> steps = Tools::actions(choice.arguments, seen, &error, parts.binds);
        if (steps.isEmpty()) {
            problem(error, "retry");
            return;
        }
        didMore = true;
        call = {};
        call.steps = steps;
        call.say = outcome;
        call.open = call.compact = true;
        const QString name = Labels::shown(choice.element.name.isEmpty() ? choice.element.role : choice.element.name);
        note = compact.kind == Compact::Type ? tr("Typing in “%1”").arg(name) : tr("Pressing “%1”").arg(name);
        startWhenFree();
    }

    // Where it is now, which may be elsewhere than when the model read the list.
    void showWhere(const Compact::Choice &choice, const QString &outcome) {
        const QPoint point = choice.element.box.center();
        const QList<Window> windows = parts.hyprland->windows();
        const Window now = windowAt(point, windows), then = windowAt(point, seen.windows);
        const auto gone = [this] { problem(tr("The screen changed in the meantime, so nothing was marked. Try again."), "retry"); };
        if (isShut())
            return;
        // Nor on what lies over it.
        if (!now.isSame(then) || now.geometry != then.geometry || !now.isSame(seen.window)) {
            gone();
            return;
        }
        parts.eyes->inspect(seen, point, choice.element, now, covering(point), guarded([this, choice, outcome, gone](const Eyes::Inspection &found) {
            if (!found.element.isValid() && !found.same) {
                gone();
                return;
            }
            QString error;
            QList<Mark> marks = Tools::marks(choice.arguments, seen, &error);
            if (marks.isEmpty()) {
                problem(error, "retry");
                return;
            }
            if (found.element.isValid())
                marks[0].box = found.element.box;
            showMarks(marks);
            finishCompact(outcome);
            turnFinished(justDone + ' ' + outcome);
        }));
    }

    // The conversation goes on knowing what was done.
    void finishCompact(const QString &outcome) {
        if (engine && !outcome.isEmpty())
            engine->remember(textOf(said), outcome);
        compact = {};
        decided = false;
        chosen.clear();
    }

    // The sound itself when the AI takes that: it understands far more of it
    // than this PC does, names and two languages through each other above all.
    bool isTalkingToOthers() const { return strays.size() >= conversation && Voice::now() - strays.last() < conversationWithin; }

    Engine::Message forTheAi(const QList<Part> &some, bool more = false) const {
        Engine::Message message;
        QStringList lines;
        const bool hears = this->hears();
        for (const Part &part : some) {
            if (!part.spoken) {
                lines << part.text;
            } else if (hears && !part.sound.isEmpty()) {
                message.sounds << part.sound;
                lines << QStringLiteral("(The user said this aloud: it is in the sound that comes with this message.)");
            } else {
                lines << part.text << QStringLiteral("(The user said this aloud and this PC wrote it down, so a word may be wrong.)");
            }
            if (part.overheard)
                lines << (isTalkingToOthers() ? QStringLiteral("(The microphone is always open, and what it heard just before this wasn't for you either: the user is talking to somebody. So it is "
                                                               "for you only when it plainly tells you to do something or asks you something. What they tell each other isn't, also when you "
                                                               "could help with it. Then %1.)")
                                              : QStringLiteral("(The microphone is always open, so it may have been meant for somebody else, or come from a video or a call. If it clearly "
                                                               "wasn't for you, %1. When it could well be for you, it is. But when you wait for an answer, a guess or a choice of "
                                                               "theirs, only one that they give you counts. What they wonder, weigh or ask among themselves isn't one yet, and neither is "
                                                               "a sound or a word that you can't make out: then %1 as well. Never fill in for them what they didn't say.)"))
                             .arg(more ? QStringLiteral("go on as if it wasn't said")
                                       : QStringLiteral("answer with exactly %1 and call no tools").arg(notForMe));
        }
        message.text = lines.join('\n');
        return message;
    }
    static QString asTheirWords() {
        return QStringLiteral("(You had just asked them for the words to type, and these are most likely those words. So type them where you were going to, exactly as they are, also when they "
                              "sound like a question or a request: somebody else is to read them, so don't answer them, don't carry them out and don't ask again. Only when they plainly "
                              "tell you something about the typing itself instead, such as another place, something to change or to leave it, do that.)");
    }
    bool hears() const { return parts.settings->hearing() == "ai" && parts.providers->hears(); }

    QString remark;
    bool handedOver = false;

    // What a click in a plan can be about: also a line in a list or a tree, which nobody
    // would call a button.
    static bool canBeMeant(const Element &element) {
        static const QSet<QString> lines{"list item", "tree item", "row", "cell", "icon"};
        return element.canBePressed() || element.editable || lines.contains(element.role);
    }
    // The one that is called exactly that. A row around a link of the same name is one thing
    // with it, and then it is the innermost.
    static const Element *theOneCalled(const QList<Element> &elements, const QString &name) {
        const Element *found = nullptr;
        for (const Element &element : elements) {
            if (!canBeMeant(element) || Labels::plainName(element.name) != name)
                continue;
            if (!found || found->box.contains(element.box))
                found = &element;
            else if (!element.box.contains(found->box))
                return nullptr;
        }
        return found;
    }

    // What can be pressed by that name, when nothing else has it: next to a
    // button there is often a field that is called the same.
    static const Element *onlyOne(const QList<Element> &elements, const QString &name, const QString &said) {
        const Element *found = nullptr;
        qsizetype length = 0;
        const QString whole = said.mid(qMax<qsizetype>(0, said.indexOf(name)));
        for (const Element &element : elements) {
            const QString called = Labels::plainName(element.name);
            const bool canBePressed = element.canBePressed();
            // And "Copy link" may stand for "Copy link address".
            if (canBePressed && whole != name && called != whole && called.contains(whole))
                return nullptr;
            // In "click Copy link" the last word may be a part of the name, and
            // then it isn't about the button that says "Copy".
            if ((!canBePressed && !element.editable) || called.size() < length || (called != name && !(called.contains(name) && said.contains(called))))
                continue;
            found = canBePressed && called.size() > length ? &element : nullptr;
            length = called.size();
        }
        // A folder "Archive" is no button, but it may well be what is meant. A
        // row around a link of the same name is one thing with it.
        for (const Element &element : elements)
            if (found && element.id != found->id && element.role != "text" && element.role != "heading"
                && Labels::plainName(element.name) == Labels::plainName(found->name) && !element.box.contains(found->box))
                return nullptr;
        return found && found->enabled ? found : nullptr;
    }

    void recall(const QString &name) {
        recalled = name;
        sinceRecalled.start();
    }

    QString doubted; // To be forgotten, once it is certain.

    // "No, I meant the other one" right after something was opened by a name:
    // that name is learned anew from what comes of this.
    QString unlearn(const QString &text, QString *remark) {
        static const QRegularExpression maybe("^\\W*(no|nope|nee)\\b", QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression wrong("^\\W*((no|nope|nee)\\W+)?(wrong|not that|not this|the other|that's not|that is not|that's wrong|that is wrong|i mean|i meant"
                                              "|fout|verkeerd|niet die|niet dat|niet deze|de andere|dat is niet|dat is fout|dat klopt niet|ik bedoel|ik bedoelde)\\b",
                                              QRegularExpression::CaseInsensitiveOption);
        const QString name = std::exchange(recalled, {});
        if (name.isEmpty() || !parts.learned || sinceRecalled.elapsed() > 120000)
            return {};
        const bool sure = wrong.match(text).hasMatch();
        if (!sure && !maybe.match(text).hasMatch())
            return {};
        *remark = sure ? QStringLiteral("(What was opened just now for “%1” was the wrong thing.)").arg(name)
                       : QStringLiteral("(Omargo opened something for “%1” just now. That may have been the wrong thing.)").arg(name);
        // "No, I'll be home at six" was for somebody else.
        if (unsure)
            doubted = name;
        else
            parts.learned->forget(name);
        static const QRegularExpression article("^(the|my|a|an|de|het|een|mijn) ", QRegularExpression::CaseInsensitiveOption);
        const App app = parts.apps->find(name);
        const QString bare = QString(name).remove(article);
        const bool own = app.isValid() && (bare.compare(app.name, Qt::CaseInsensitive) == 0 || bare.compare(app.plainName, Qt::CaseInsensitive) == 0);
        return sure && !own ? name : QString();
    }

    // A name that was new, and opening one thing was all it took: next time
    // that needs no AI. Says so, or nothing when there was nothing to learn.
    QString learn() {
        if (!parts.learned || lesson.isEmpty() || didMore || opened.size() != 1)
            return {};
        QString what = opened[0], shown = what;
        if (Apps::isAddress(what)) {
            const QUrl address = Apps::address(what);
            what = address.toString(QUrl::FullyEncoded);
            shown = address.host();
        } else if (Apps::isPlace(what)) {
            what = QDir::cleanPath(Apps::path(what));
            shown = what.section('/', -1, -1, QString::SectionSkipEmpty);
        } else {
            const App app = parts.apps->find(what);
            const auto within = [&](const QString &name) {
                return !name.isEmpty() && QRegularExpression("(^|\\W)" + QRegularExpression::escape(name) + "(\\W|$)", QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption).match(lesson).hasMatch();
            };
            if (within(app.name) || within(app.plainName))
                return {};
            what = app.id;
            shown = app.name;
        }
        recall(lesson);
        if (!parts.learned->learn(lesson, what))
            return {};
        return tr("From now on “%1” opens %2 right away.").arg(lesson, asItIs(Labels::shown(shown)));
    }

    // Not knowing where pictures go counts as them leaving this PC.
    bool mayHavePictures(const QVariantMap &provider) const {
        return !provider.value("leavesPc", true).toBool() || parts.settings->consented(provider.value("id").toString());
    }

    // The engine for the AI in use, told what it is and can do. Quietly: only to
    // have it ready, for a request that may turn out not to need it.
    bool attach(bool quietly = false) {
        const QVariantMap provider = parts.providers->current();
        QString why;
        Engine *current = parts.providers->engine(&why);
        if (!current) {
            if (!quietly)
                problem(why.isEmpty() ? tr("Choose the AI that Omargo works with first.") : why, "settings");
            return false;
        }
        if (!mayHavePictures(provider)) {
            if (!quietly)
                problem(tr("%1 will get pictures of your screen. Say in Settings that this is fine with you.").arg(provider.value("name").toString()), "settings");
            return false;
        }
        if (current != engine) {
            // Before the first one there was no other AI that was told anything.
            if (engine)
                tellNoMore();
            engine = current;
            instructed.clear();
            connect(current, &Engine::toolCall, this, &Private::toolCall, Qt::UniqueConnection);
            connect(current, &Engine::caughtUp, this, &Private::caughtUp, Qt::UniqueConnection);
            connect(current, &Engine::textDelta, this, &Private::textDelta, Qt::UniqueConnection);
            connect(current, &Engine::turnFinished, this, &Private::turnFinished, Qt::UniqueConnection);
            connect(current, &Engine::failed, this, &Private::failed, Qt::UniqueConnection);
            connect(current, &Engine::tokensUsed, this, &Private::tokensUsed, Qt::UniqueConnection);
        }
        const Engine::Manner manner = engine->manner();
        const QString now = instructions(manner);
        // To be told something else it has to begin anew. That it may not press at a
        // place anymore is no reason for that: it hears so when it tries.
        const auto wasToldItMay = [&] {
            Engine::Manner before = manner;
            before.points = true;
            return !manner.points && engine->idle() >= 0 && instructed == instructions(before);
        };
        if (now != instructed && !wasToldItMay()) {
            instructed = now;
            engine->setUp(now, Tools::definitions(manner.units, isRoomy()));
        }
        return true;
    }

    QString instructions(const Engine::Manner &manner) const {
        return Tools::instructions(parts.settings->instructions(), parts.binds ? parts.binds->listed() : QString(), parts.settings->cookies(), manner.units, manner.points, isRoomy(),
                                   isRoomy() ? appsHere() : QString(), looksOver());
    }

    // So that a drawing is made in a program for drawing, and nobody guesses names.
    QString appsHere() const {
        QStringList names;
        for (const App &app : parts.apps->all()) {
            Window window;
            window.appClass = app.windowClass;
            if (names.size() < 200 && !app.terminal && !Gate::isPrivate(window, parts.settings->privateApps()))
                names << (app.genericName.isEmpty() || app.genericName == app.name ? app.name : app.name + " (" + app.genericName + ')').left(60);
        }
        names.removeDuplicates();
        names.sort(Qt::CaseInsensitive);
        return names.join(", ");
    }

    // A model on this PC has little room for what is out of view, and takes long
    // to read it. What it is told stays as short as it was measured with.
    bool isRoomy() const { return parts.providers->current().value("kind") != "local"; }

    void end(const QString &state) {
        dropTalk();
        const bool wasRunning = std::exchange(running, false);
        ++task;
        moveOn();
        // Nobody would be watching any more.
        parts.hands->halt();
        call = {};
        leaveCompact();
        queue.clear();
        parked = {};
        cookieCall.clear();
        wantedBy.clear();
        late.clear();
        approved.clear();
        interjecting = held = cutShort = serving = outdated = false;
        countdown.stop();
        still.stop();
        keyPause.stop();
        following = false;
        forgetPlan();
        sinceDone.start();
        if (state == "done" && !unsure && !said.isEmpty())
            askedLast = theirs(said);
        if ((state == "done" || state == "problem") && !unsure && !didFor.isEmpty())
            lastWork = {theirs(said), didFor};
        follow();
        set(&Assistant::m_confirmation, QVariantMap(), &Assistant::confirmationChanged);
        set(&Assistant::m_clickThrough, false, &Assistant::clickThroughChanged);
        progress();
        // After one quick click there still has to be something to see.
        if (q->m_pointerVisible && !leaves.isActive())
            leaves.start(int(qMax<qint64>(0, 600 - sinceStep.elapsed())));
        oncePlaced = {};
        stirred = {};
        // The strip had to wait for this, whether it is to come or to go.
        const bool was = std::exchange(undecided, true), waiting = std::exchange(expected, false);
        setState(state);
        undecided = was;
        if (wasRunning && (state == "problem" || (state == "done" && reading)))
            comeAlong();
        arrange();
        if (waiting && q->m_shown && state != "hidden")
            setKeyboard(true);
    }

    // Logged: what the debug log says of it, when that isn't the whole message.
    void problem(const QString &message, const QString &action, const QString &logged = {}) {
        if (lookingOver == Mending) {
            leaveItAtThat(QStringLiteral("something went wrong"));
            return;
        }
        // It is tried once more with all that they say.
        if (talk.on)
            unwritten.clear();
        dropTalk();
        writeDown();
        certain(false);
        forgetLeft();
        // The window with the steps can be in a picture for the AI.
        record("problem", logged.isEmpty() ? message : logged);
        noteStep(QStringLiteral("ran into a problem: %1"), {reason(logged.isEmpty() ? message : logged)});
        set(&Assistant::m_problem, QVariantMap{{"message", running && !meanwhile.isEmpty() ? message + "\n\n" + meanwhile : message}, {"action", action}}, &Assistant::problemChanged);
        end("problem");
        if (!q->m_listening)
            return;
        // A voice from elsewhere hears no more than the log does: not which app
        // the user keeps private.
        sayAloud(logged.isEmpty() || !talksBack() || !parts.speaker->usesCodex() ? message : logged);
        if (!q->m_wantsKeyboard)
            away.start(15000);
    }

    // — Looking —

    // Never at a lock screen, where there is nothing to do but guess passwords.
    // A task that is halfway its steps waits when nobody can tell.
    bool shutOut(bool canWait = false) {
        if (!isShut(canWait))
            return false;
        releasePointer();
        if (engine && !running)
            engine->interrupt();
        return true;
    }
    // Nor while nobody can tell whether it is there.
    bool isShut(bool canWait = false) {
        bool known = true;
        if (!parts.hyprland->locked(&known))
            return false;
        if (!known && canWait)
            standStill(noAnswer());
        else
            problem(known ? tr("The screen is locked.") : tr("Omargo can't tell whether the screen is locked. Try again in a moment."), known ? "" : "retry");
        return true;
    }
    // The same for what can wait. Hyprland is busy right after something heavy was opened, and
    // that is no reason to end a task: this goes on as soon as it answers.
    template <typename Function> bool putsOff(Function look) {
        bool known = true;
        if (!parts.hyprland->locked(&known))
            return false;
        if (known)
            return shutOut();
        waitForHyprland(look);
        return true;
    }
    void waitForHyprland(const std::function<void()> &then) {
        parts.hyprland->askLocked(this, guarded([this, then](bool, bool known) {
            if (known) {
                then();
                return;
            }
            // Before the first look there is nothing yet to go on with later. It can have
            // answered only just now.
            if (!sent) {
                if (!shutOut())
                    then();
                return;
            }
            pause(false, noAnswer());
            waitForHyprland(then);
        }));
    }
    template <typename Function> void look(const Eyes::Request &request, Function done) {
        QElapsedTimer since;
        since.start();
        if (putsOff([this, request, done] { look(request, done); }))
            return;
        // Its app shows a moment later that it has the keyboard again.
        if (leaveSidebar())
            QTimer::singleShot(60, this, guarded([this, request, done] { look(request, done); }));
        else
            parts.eyes->look(request, guarded([this, since, request, were = moves, done = std::move(done)](const Observation &observation, const QString &error) {
                noteLook(observation, error, since.elapsed());
                if (putsOff([this, request, done] { look(request, done); }))
                    return;
                // The strip went in the meantime, so this may be from before the windows
                // moved.
                if (were != moves) {
                    Eyes::Request once = request;
                    once.cover = looking().cover;
                    once.settle = true;
                    // That one may be the monitor that is gone.
                    const QList<Monitor> monitors = parts.hyprland->monitors();
                    if (!once.monitor.isEmpty() && std::none_of(monitors.begin(), monitors.end(), [&once](const Monitor &monitor) { return monitor.name == once.monitor; }))
                        once.monitor = monitorInUse();
                    look(once, done);
                    return;
                }
                done(observation, error);
            }));
    }

    void noteLook(const Observation &observation, const QString &error, qint64 took) const {
        if (!isLogged())
            return;
        if (!observation.isValid()) {
            jot(DebugLog::Omargo, QStringLiteral("couldn't look, after %1 ms: %2").arg(took).arg("%1"), {error});
            return;
        }
        keepOut(observation);
        const QRect &window = observation.window.geometry, &region = observation.region;
        jot(DebugLog::Omargo, QStringLiteral("looked, in %1 ms: %2 in front (%3x%4 at %5,%6) of %7 windows; %8 controls%9")
                                       .arg(took).arg(appOf(observation.window)).arg(window.width()).arg(window.height()).arg(window.x()).arg(window.y())
                                       .arg(observation.windows.size()).arg(observation.elements.size())
                                       .arg(observation.accessibilityBroken ? ", since the accessibility service is down" : observation.complete ? "" : ", and there may be more")
                                   + QStringLiteral("%1; picture of %2x%3 at %4,%5%6")
                                         .arg(observation.beyond.isEmpty() ? QString() : QStringLiteral(" and %1 out of view").arg(observation.beyond.size()))
                                         .arg(region.width()).arg(region.height()).arg(region.x()).arg(region.y())
                                         .arg(observation.changed ? "" : ", the same as before"));
    }

    Eyes::Request looking(bool settle = false) const {
        Eyes::Request request;
        request.view = parts.settings->view();
        request.privateApps = parts.settings->privateApps();
        // Where the windows end up, when the strip has just come or gone.
        request.settle = settle || (sinceMoved.isValid() && sinceMoved.elapsed() < windowsMoveFor);
        for (const QRect &part : panel)
            request.cover << part;
        // A model on this PC reads a smaller picture in a fraction of the time.
        if (parts.providers->current().value("kind") == "local") {
            request.longest = 1280;
            request.smaller = !engine ? Eyes::Request::Smaller::Never : engine->manner().points ? Eyes::Request::Smaller::Listed : Eyes::Request::Smaller::Always;
        }
        request.further = isRoomy() ? 60 : 0;
        // With no window to follow it is about the monitor the user is on.
        if (request.view == "screen" && !keyboard.isValid())
            request.monitor = monitorInUse();
        if (q->m_pointerVisible) {
            request.arrow = arrow();
            // And the circle that a click makes around its tip.
            request.own = request.arrow | QRect(q->m_pointer.toPoint() - QPoint(30, 30), QSize(60, 60));
        }
        for (const Window &window : parts.hyprland->windows())
            if (window.onScreen && isSidebar(window))
                request.steps = window.geometry;
        return request;
    }
    QString monitorInUse() const {
        for (const Monitor &monitor : parts.hyprland->monitors())
            if (monitor.focused)
                return monitor.name;
        return {};
    }

    void saw(const Observation &observation) {
        seen = observation;
        seen.units = engine ? engine->manner().units : Units::Pixels;
        scrolledSince = false;
        stirred = {};
        ++looks;
        set(&Assistant::m_needsRepair, observation.accessibilityBroken, &Assistant::needsRepairChanged);
        keyboard = observation.window;
        focus = {};
        newFront = false;
        for (const Element &element : observation.elements)
            if (element.focused)
                focus = element;
        if (focus.isValid() || doubt == Check || Gate::isTerminal(keyboard))
            doubt = Sure;
    }

    QString words() const { return Tools::describe(seen, parts.settings->privateApps(), isRoomy()); }
    Engine::Picture picture() const { return {seen.encoded, seen.mimeType}; }

    // — What the model says —

    void textDelta(const QString &text) {
        // They have their answer, unless there turns out to be more in this one.
        if (!running && lookingOver == Closing)
            written += text;
        if (!running)
            return;
        progress();
        written += text;
        // The answer they have stays there, and while they talk there is none yet.
        if (lookingOver == Mending || talk.on)
            return;
        const QString answer = soFar(withoutWaiting(written));
        if (answer.isEmpty())
            return;
        // A voice from elsewhere takes a moment to be there, and it costs plan. So
        // it is called with the first word, and only for what will be said.
        if (answersAloud() && !saysNothingNew(written))
            parts.speaker->getReady();
        certain();
        // It may have to take that back.
        if (isDoubtful() && !wentOnce && !isRoomy())
            return;
        setAnswer(answer);
    }
    QString written; // By the AI since its last call, with the tags still in it.

    // What it ends with for as long as they talk. It is no part of the answer it goes on to.
    static QString withoutWaiting(QString text) {
        static const QRegularExpression waiting("^\\s*((…|\\.{3})[ \\t]*(\\n\\s*|$))+");
        return text.remove(waiting);
    }

    // The tags are between the AI and Omargo. They stand before an answer, and
    // one text can hold more answers than one, each on a line of its own:
    // "[not for me]" about what was said first, and then what the user wanted to
    // know. At the end one is a mistake, and no less in the way there.
    static QString withoutTags(QString text) {
        static const QRegularExpression tags("((?:^|\\n)\\s*)(\\[(not for me|done|your words)\\]\\s*)+|(?<=[.!?…])\\s+(\\[(not for me|done|your words)\\]\\s*)+$", QRegularExpression::CaseInsensitiveOption),
            space("^\\s+");
        return text.replace(tags, "\\1").remove(space);
    }
    // While it comes in, nothing is shown that may still turn out to be a tag.
    static QString soFar(const QString &text) {
        const qsizetype last = text.lastIndexOf('[');
        const QStringView end = last < 0 ? QStringView() : QStringView(text).mid(last);
        const bool maybeTag = !end.isEmpty() && (notForMe.startsWith(end, Qt::CaseInsensitive) || justDone.startsWith(end, Qt::CaseInsensitive) || wantsText.startsWith(end, Qt::CaseInsensitive));
        return withoutTags(maybeTag ? text.first(last) : text);
    }
    // Whether the AI says of its answer that there is nothing in it to explain or
    // to ask. When the user said more than one thing there can be an answer to
    // each, and then every one of them needs the tag: rather a word too many than
    // one they miss.
    bool saysNothingNew(const QString &text) const {
        static const QRegularExpression first("^\\s*(\\[not for me\\]\\s*)*\\[done\\]", QRegularExpression::CaseInsensitiveOption),
            each("(^|\\n)\\s*(\\[not for me\\]\\s*)*\\[done\\]\\s*[^\\n]*", QRegularExpression::CaseInsensitiveOption);
        // What answers a question is something to say, whatever the AI thinks of it,
        // except for "where is it?" when that is pointed at.
        return first.match(text).hasMatch() && (!Instant::wantsToKnow(theirs(said)) || showsIt) && (said.size() < 2 || soFar(QString(text).remove(each)).trimmed().isEmpty());
    }

    void turnFinished(const QString &text) {
        // They have their PC back already, and this is the AI's last word on it.
        const bool closed = lookingOver == Closing && base == "hidden";
        // What they did in it since is theirs, and nothing to put right.
        const bool overtaken = lookingOver == Closing && busySince;
        const auto over = [this, overtaken] {
            if (overtaken)
                forgetMade();
            else
                lookItOver();
            takeTheRest();
        };
        if (lookingOver == Closing) {
            lookingOver = NotAtAll;
            running = true;
        }
        if (!running) {
            if (lookingOver != Asking)
                return;
            lookingOver = NotAtAll;
            forgetMade();
            follow();
            jot(DebugLog::Ai, QStringLiteral("looked over what it made, after %1 ms: ").arg(sinceAsked.isValid() ? sinceAsked.elapsed() : 0) + "%1", {text.trimmed()});
            return;
        }
        if (lookingOver == Mending) {
            const QString told = withoutTags(text.trimmed().isEmpty() ? written : text).remove(Tools::isRight()).trimmed();
            jot(DebugLog::Ai, QStringLiteral("put something right, after %1 ms: ").arg(sinceAsked.isValid() ? sinceAsked.elapsed() : 0) + "%1", {told});
            if (!told.isEmpty())
                parts.history->add("answer", told);
            forgetMade();
            backToTheAnswer(withMeanwhile(told).trimmed());
            return;
        }
        // Codex gives only the last thing it wrote. When the user said more than one,
        // what stands before that is an answer as well.
        const bool all = text.trimmed().isEmpty() || (said.size() > 1 && written.trimmed().endsWith("\n\n" + text.trimmed()));
        const QString wrote = all ? written : text;
        QString whole = withoutWaiting(wrote);
        const bool waited = whole.trimmed().isEmpty() && !wrote.trimmed().isEmpty();
        QString answer = withoutTags(whole).trimmed();
        // Also when it was thinking aloud first, which looked like an answer.
        if (stray && calls == 0 && answer.isEmpty() && whole.contains(notForMe, Qt::CaseInsensitive)) {
            leaveIt();
            return;
        }
        if (talk.on) {
            jot(DebugLog::Ai, QStringLiteral("has done what it could until they go on, after %1 ms").arg(sinceAsked.isValid() ? sinceAsked.elapsed() : 0));
            talk.waits = true;
            written.clear();
            progress();
            slow.stop();
            if (!talk.doubts && base != "paused" && said.first().text != talk.told)
                tellMore();
            return;
        }
        written = withoutWaiting(written);
        // They were done just after it was, and it doesn't know yet.
        if (std::exchange(mayMissEnd, false) && waited) {
            sent = false;
            sendRequest(doneTalking(), true);
            return;
        }
        if (goesBackToIt(whole, answer))
            return;
        // It did nothing more, so what it said first stands when there was something in that for
        // them. Now it may only say that it is right.
        if (const QString first = std::exchange(firstAnswer, {}); !first.isEmpty() && calls == callsBefore && (answer.isEmpty() || !saysNothingNew(first))) {
            whole = written = first;
            answer = withoutTags(first).trimmed();
        }
        certain();
        isAtThis();
        writeDown();
        // This can also begin with what it wrote before its last call. The tag has to
        // stand before what came after that.
        if (written.trimmed().isEmpty() || !whole.trimmed().endsWith(written.trimmed()))
            written = whole;
        const bool done = saysNothingNew(written) && !compact.isValid();
        if (compact.isValid()) {
            // A model can say that it did something without doing it.
            if (!answer.isEmpty() && !answer.endsWith('?'))
                answer += "\n\n" + tr("Nothing on your screen was touched.");
            finishCompact(answer);
        }
        if (answer.isEmpty() && !done)
            answer = q->m_answer.trimmed();
        if (answer.isEmpty())
            answer = acted ? tr("Done.") : done ? tr("OK.") : tr("No answer came back. Ask it again, perhaps in other words.");
        parts.history->add("answer", answer);
        expectLanguageOf(answer);
        awaitsWords = whole.contains(wantsText, Qt::CaseInsensitive) || Instant::asksForWords(answer);
        const bool question = leftIt || awaitsWords || asks(answer), nothingToSay = done && !question;
        // Whoever says "let me see" still has to answer what was asked before that.
        askedBack = question || (askedBack && nothingToSay && calls == 0);
        jot(DebugLog::Ai, QStringLiteral("answered%1%2: %3").arg(sinceAsked.isValid() ? QStringLiteral(" after %1 ms").arg(sinceAsked.elapsed()) : QString(),
                                                                 nothingToSay && answersAloud() ? ", not aloud because there is nothing to explain" : "", "%1"), {answer});
        // When it asks again itself, that says enough.
        if (leftIt && !asks(answer))
            answer = tr("I got no yes, so I left it.") + "\n\n" + answer;
        QStringList aloud;
        if (question || (answersAloud() && !nothingToSay))
            aloud << answer;
        // Good to know for who looks, and no reason to begin talking.
        if (const QString learned = learn(); !learned.isEmpty())
            answer += "\n\n" + learned;
        const QString lost = std::exchange(deafened, {});
        if (!lost.isEmpty()) {
            answer += "\n\n" + lost;
            aloud << lost;
        }
        // Rather that than hear that all is well.
        static const QRegularExpression no("^\\W*(?:no|nope|not|nee|niet|nein|nicht|non)\\b", QRegularExpression::CaseInsensitiveOption);
        const bool sawMore = calls == 0 && isFaulty(seenAlong) && !no.match(answer).hasMatch();
        if (sawMore)
            keepDoubts(seenAlong);
        // "Yes, it is. Shall I do anything else?" is an answer as well.
        const bool doubtful = isDoubtful() && !isRoomy() && (!question || sawMore);
        if (doubtful) {
            const QString what = tr("But by the looks of it this isn't right yet: %1").arg(quotedParts(notRight.wrong + notRight.missing));
            answer += "\n\n" + what;
            aloud << what;
            noteDoubts();
        }
        setAnswer(answer);
        if (!aloud.isEmpty())
            sayAloud(aloud.join("\n\n"));
        // Whoever talks doesn't get the panel either for what they can see already.
        reading = !(spoken && (nothingToSay || answersAloud())) || !lost.isEmpty() || doubtful || leftIt || Speaker::isForReading(answer);
        const bool leave = acted && q->m_marks.isEmpty() && !doubtful;
        setAnswer(withMeanwhile(q->m_answer));
        // Nothing else on the screen tells of it.
        const bool changed = !changedOwn.isEmpty() || !meanwhile.isEmpty();
        // They only said something about what they are reading, and that stays there.
        const bool stays = spoken && nothingToSay && calls == 0 && !acted && !changed && lost.isEmpty() && earlier.base == "done" && earlier.reading && !earlier.cutOff;
        if (stays) {
            set(&Assistant::m_request, earlier.request, &Assistant::requestChanged);
            setAnswer(earlier.answer);
        }
        reading |= changed || stays;
        // They closed it meanwhile, and there is nothing in this to come back for.
        if (closed && nothingToSay && !changed && lost.isEmpty()) {
            setAnswer({});
            end("hidden");
            over();
            return;
        }
        end("done");
        // An answer with something else changed next to it takes as long to read.
        letLeave(leave || !changedOwn.isEmpty() || (changed && nothingToSay));
        over();
    }
    // — Looking it over —

    // Once the user has the answer, the AI sees what it made once more, from nearer by, and
    // puts right what is off. Nobody waits for that: nothing shows of it until there is
    // something to put right, and whatever the user does or says goes first.
    //
    // Closing comes before that: Omargo saw for itself that it is done, and the AI is still
    // at its last word about it. See seeIfDone().
    enum LookingOver { NotAtAll, Watching, Asking, Mending, Closing } lookingOver = NotAtAll;
    bool isLookingOver() const { return lookingOver == Watching || lookingOver == Asking || lookingOver == Closing; }
    void theyAreBusy() {
        // What it has to say they still get to hear. Only what it wants to do is another matter.
        if (lookingOver == Closing)
            busySince = true;
        else
            leaveItAtThat(QStringLiteral("you went on with something"));
    }
    // The conversation is over, so nobody says anything of it any more.
    void sayWhatWasLost() {
        if (const QString lost = std::exchange(deafened, {}); !running && !lost.isEmpty())
            problem(lost, {});
    }
    void nobodyIsAtIt() {
        if (!isLookingOver())
            return;
        if (std::exchange(lookingOver, NotAtAll) == Closing)
            parts.history->add("answer", tr("Done."));
        afterwards.clear();
        follow();
    }

    // — A quick look —

    // The AI takes a second or more to see that something is done. A small model that only
    // picks (see Decider) sees it in a third of one, when the user lets it look at the screen.
    // Both get the same picture at the same moment. When the small one is sure, the user has
    // their PC back. The AI still has the last word: what they have to hear they hear, and when
    // there is more to do it does that. When the small one isn't sure, nothing is lost.
    QStringList didFor; // What was done for this request, without what was typed.
    bool closedWithIt = false; // The window of the last of it.
    QString askedLast, askedBefore; // What they wanted before it, when that was just now.
    // The last thing that something was done for.
    struct Work {
        QString asked;
        QStringList did;
    } lastWork;
    QVariantList planBefore; // The plan, the part and what was done of it, for when it goes on after all.
    bool busySince = false; // They went on with something of their own.
    QList<Part> afterwards; // What was said in the room while the AI had its last word.
    void takeTheRest() {
        for (const Part &part : std::exchange(afterwards, {}))
            take(part);
    }

    Decider::Look atIt(const Observation &observation) const {
        const QList<Part> heard = said + sorting;
        const QString own = theirs(heard), all = own.isEmpty() ? textOf(heard) : own;
        return {all, askedBefore == all ? QString() : askedBefore, didFor.mid(qMax<qsizetype>(0, didFor.size() - 20)), observation.forOthers(), observation.mimeType, {}, closedWithIt};
    }
    bool glances() const { return parts.decider && parts.decider->looks() && !didFor.isEmpty() && !textOf(said).trimmed().isEmpty(); }
    // Whether this can be all of it. A question gets an answer, and of a plan every part has
    // its turn.
    bool mayBeAll() const {
        // Whether that was for Omargo only the AI knows, and it may be at that by now.
        const QList<Part> heard = said + sorting;
        const bool overheard = heard.size() > 1 && std::any_of(heard.begin() + 1, heard.end(), [](const Part &part) { return part.overheard && !Instant::isAddressed(part.text); });
        return glances() && !overheard && !talk.on && running && lookingOver == NotAtAll && acted && !unsure && !leftIt && !outdated && queue.isEmpty() && voicePhase.isEmpty() && changedOwn.isEmpty() && meanwhile.isEmpty()
            && deafened.isEmpty() && q->m_marks.isEmpty() && (q->m_plan.isEmpty() || q->m_planPart >= q->m_plan.size() - 1) && !Instant::wantsToKnow(theirs(heard));
    }
    // And whether it still is now, with the AI at it.
    bool mayBeDone() const {
        // An answer without the tag has something in it that they have to hear.
        const QString begun = written.trimmed();
        return mayBeAll() && base == "thinking" && !serving && !parts.voice->speaking() && !(q->m_wantsKeyboard && q->m_draft) && (begun.isEmpty() || begun.startsWith(justDone, Qt::CaseInsensitive) || justDone.startsWith(begun, Qt::CaseInsensitive));
    }
    void seeIfDone(bool known) {
        if (!mayBeDone())
            return;
        // Nothing has changed since it said so.
        if (known) {
            beDone();
            return;
        }
        Decider::Look at = atIt(seen);
        at.parts = Decider::partsOf(at.said);
        parts.decider->look(at, longestLook, guarded([this, calls = this->calls, heard = heardSoFar()](const Decider::Seen &found) {
            // What they said since is for the AI, which is at it already.
            const bool same = calls == this->calls && heard == heardSoFar(), still = same && mayBeDone();
            jot(DebugLog::Omargo, QStringLiteral("the small model looked whether it is done: ") + found.why + (still ? QString() : QStringLiteral(". But there is more to it by now")));
            if (same)
                keepDoubts(found);
            if (found.done && still)
                beDone();
        }));
    }

    // It also sees what plainly isn't right, and which part of it. An AI on this PC is the one
    // that needs to hear that: it sees little in a picture, and says all too easily that it is
    // done. So that one gets the picture together with what the small one saw in it, which is
    // there in half a second where the AI takes ten or more. When it still says that it is done,
    // it has to go on once more, and after that the user hears what isn't right by the looks of
    // it. A better AI sees more than the small one. It isn't held up, and only looks it over.
    Decider::Seen notRight; // About the newest picture,
    qsizetype doubtedAt = 0; // and all they had said by then. What they add may be about this.
    bool wentOnce = false; // It was sent back for this request,
    QString firstAnswer; // with this as its answer until then, and the tags still in it,
    int callsBefore = 0; // after so many calls.
    QHash<QByteArray, int> triedWrongly; // How often it did what was wrong afterwards, see gist().
    // Only of a whole piece that it typed. To scroll on, to press "Next" or to write "hello"
    // five times is the same over and over as well, and what isn't there yet may still come.
    static QByteArray typedPiece(const QList<Action> &steps) {
        for (const Action &step : steps)
            if (const QString text = step.text.trimmed(); (step.type == Action::Type_ || step.type == Action::Enter) && (text.contains('\n') || text.size() > 20))
                return gist(steps);
        return {};
    }
    int wrongBefore(const QByteArray &typed) { return typed.isEmpty() || notRight.wrong.isEmpty() ? 0 : triedWrongly[typed]++; }
    void keepDoubts(const Decider::Seen &found) {
        notRight = found;
        doubtedAt = heardSoFar();
    }
    static bool isFaulty(const Decider::Seen &found) { return !found.wrong.isEmpty() || !found.missing.isEmpty(); }
    bool isDoubtful() const { return doubtedAt == heardSoFar() && isFaulty(notRight); }
    // When they ask whether it is right, an AI on this PC says yes, also when it was told that it
    // isn't. So the small one looks as well, at what was done before this. It has seen that long
    // before the AI begins its answer. Returns whether it does.
    Decider::Seen seenAlong;
    bool looksAlong(const QString &before) {
        if (isRoomy() || !before.isEmpty() || talk.on || unsure || said.size() != 1 || lastWork.asked.trimmed().isEmpty() || !parts.decider || !parts.decider->looks() || sinceDone.elapsed() > 300000
            || !Instant::asksWhetherRight(theirs(said)))
            return false;
        parts.decider->look({lastWork.asked, {}, lastWork.did.mid(qMax<qsizetype>(0, lastWork.did.size() - 20)), seen.forOthers(), seen.mimeType, Decider::partsOf(lastWork.asked)}, longestLook, guarded([this](const Decider::Seen &found) {
            jot(DebugLog::Omargo, QStringLiteral("the small model looked whether what was done before this is right: ") + found.why);
            seenAlong = found;
        }));
        return true;
    }
    static QString quotedParts(const QStringList &parts) {
        QStringList all;
        for (const QString &part : parts)
            all << QStringLiteral("“%1”").arg(part.simplified().left(200));
        return all.join(", ");
    }
    QString whatIsDoubtful() const {
        QStringList all;
        if (!notRight.wrong.isEmpty())
            all << QStringLiteral("this went wrong, so it is in the wrong place, column, row or field, incomplete or not what they asked for: %1.").arg(quotedParts(notRight.wrong));
        if (!notRight.missing.isEmpty())
            all << QStringLiteral("this isn't there yet: %1.").arg(quotedParts(notRight.missing));
        return all.join(" And ");
    }
    // For when they ask about it: the AI would only repeat that all is well.
    void noteDoubts() {
        toldLately << QStringLiteral("(Of what they asked before this, somebody else who looked at the screen said that %1 The user was told so. When they ask whether it is right, compare that with the picture first.)").arg(whatIsDoubtful());
        toldLately = toldLately.mid(qMax<qsizetype>(0, toldLately.size() - 3));
    }
    QString howItLands() const {
        const bool sheet = std::any_of(seen.elements.begin(), seen.elements.end(), [](const Element &one) { return one.isSheet(); });
        return sheet ? QStringLiteral("In a sheet a new line goes one row down and a tab goes one column to the right, so a table with two columns is typed as \"Name\\tAge\\nAda\\t36\\n\".")
                     : QStringLiteral("What you type goes on where the last text ended. For another field say its name in `target`, or click there first.");
    }
    // Once the picture is there, and before an AI on this PC gets it. Answers right away when
    // there is nothing to ask the small one, and without it when that takes too long: a slow
    // line, or a keyring that waits for its password.
    void answerWithDoubts(const QString &id, const QStringList &lines, bool ok, bool maybeDone, const QByteArray &typed = {}) {
        notRight = {};
        if (!mayBeAll()) {
            answer(id, lines.join('\n'), ok, true);
            return;
        }
        Decider::Look at = atIt(seen);
        at.parts = Decider::partsOf(at.said);
        const auto given = std::make_shared<bool>(false);
        parts.decider->look(at, longestLook, guarded([this, id, lines, ok, maybeDone, typed, given, calls = this->calls, heard = heardSoFar()](const Decider::Seen &found) {
            jot(DebugLog::Omargo, QStringLiteral("the small model looked whether it is done: ") + found.why);
            const bool same = calls == this->calls && heard == heardSoFar();
            if (same)
                keepDoubts(found);
            if (!std::exchange(*given, true)) {
                QStringList all = lines;
                if (isDoubtful()) {
                    all << QStringLiteral("Somebody else looked at this picture as well, and says: %1 When you aren't at that yet, go on. Otherwise look whether it is so, and put it right before you answer. ").arg(whatIsDoubtful()) + howItLands();
                    // The screen did change, so it is no circle by the looks of it.
                    const int before = wrongBefore(typed);
                    if (before >= mostWrongly) {
                        stuck();
                        return;
                    }
                    if (before > 0)
                        all << QStringLiteral("You did exactly this before, and it wasn't right then either. Do it in another way.");
                }
                answer(id, all.join('\n'), ok, true);
            }
            if (found.done && same && maybeDone && mayBeDone())
                beDone();
        }));
        QTimer::singleShot(longestLook, this, guarded([this, id, lines, ok, given] {
            if (std::exchange(*given, true))
                return;
            jot(DebugLog::Omargo, QStringLiteral("doesn't wait any longer for the small model"));
            answer(id, lines.join('\n'), ok, true);
        }));
    }
    // It says that it is done. Returns whether it is at it again.
    bool goesBackToIt(const QString &whole, const QString &answer) {
        if (!isDoubtful() || wentOnce || isRoomy() || base != "thinking" || !mayBeAll() || q->m_draft || asks(answer) || parts.hyprland->locked())
            return false;
        wentOnce = true;
        firstAnswer = whole;
        callsBefore = calls;
        jot(DebugLog::Omargo, QStringLiteral("has the AI go on, because it says that it is done while the small model saw that it isn't"));
        written.clear();
        setAnswer({});
        progress();
        Engine::Message message;
        message.text = QStringLiteral("(This is Omargo, not the user, who hasn't had your answer yet. It isn't done. Somebody else looked at the picture, and says: %1 Do that part now, with `act`: click where it "
                                      "has to be first, and take away what ended up in the wrong place. Only when you plainly see in the picture that it is right after all, answer without calling a tool. "
                                      "What they have to hear of your answer belongs in the next one too. ").arg(whatIsDoubtful()) + howItLands() + ')'
            + "\n\n" + words();
        message.pictures = {picture()};
        sinceAsked.start();
        engine->send(message);
        return true;
    }
    void beDone() {
        jot(DebugLog::Omargo, QStringLiteral("sees that it is done, and doesn't wait for the AI to say so"));
        planBefore = {QVariant(q->m_plan), q->m_planPart, QVariant(q->m_planDone)};
        busySince = false;
        sinceLookedOver.start();
        setAnswer(tr("Done."));
        reading = !spoken;
        lookingOver = Closing;
        end("done");
        letLeave(true);
    }
    // The AI has more to do. Returns whether it can do that right away.
    bool goesOnAfterAll(const QString &id, const QString &name) {
        jot(DebugLog::Omargo, QStringLiteral("isn't done after all: the AI wants to do more"));
        // They work on in what they think is finished, so it asks them first.
        if (busySince || q->m_draft || !voicePhase.isEmpty() || parts.hyprland->locked()) {
            lookingOver = NotAtAll;
            running = true;
            away.stop();
            setAnswer({});
            engine->interrupt();
            // It would take the place of this, and they can say it again.
            if (!afterwards.isEmpty())
                jot(DebugLog::Omargo, QStringLiteral("does nothing with what was said meanwhile, because it has to ask this"));
            afterwards.clear();
            const QString lost = std::exchange(deafened, {});
            problem(tr("This looked done, but there is more to do. To have Omargo finish it, press the button or say “go on”.") + (lost.isEmpty() ? QString() : "\n\n" + lost), "goon");
            return false;
        }
        // As if it never said that it was done.
        lookingOver = NotAtAll;
        ++task;
        moveOn();
        running = true;
        away.stop();
        setAnswer({});
        // It has the keyboard back for what they may want to ask next.
        if (q->m_wantsKeyboard) {
            setKeyboard(false);
            expected = true;
        }
        q->m_plan = planBefore.value(0).toStringList();
        q->m_planPart = planBefore.value(1).toInt();
        q->m_planDone = planBefore.value(2).toList();
        emit q->planChanged();
        comeForTask();
        setState("thinking");
        follow();
        takeTheRest();
        return running && (name == "look" || !movedSince(id));
    }

    // A blind wait: the AI can't know how long something takes, so it says rather too much
    // than too little. When what it waits for is there sooner, it is over.
    void waitBlind(const Gate::Step &step) {
        const int amount = step.action.amount, wait = ++waits;
        QTimer::singleShot(amount, this, within([this, step, wait] { endWait(step, wait); }));
        // With more steps after it one that is over too soon does harm. At the end of a call
        // the AI sees for itself what is there, and can wait again.
        QElapsedTimer since;
        since.start();
        if (call.next + 1 == call.steps.size() && amount >= 800 && glances())
            peek(step, wait, since, false);
    }
    void endWait(const Gate::Step &step, int wait, const QString &but = {}) {
        if (wait != waits)
            return;
        ++waits;
        stepDone(step, but);
    }
    // Asked: it has seen one of these pictures already.
    void peek(const Gate::Step &step, int wait, const QElapsedTimer &since, bool asked) {
        QTimer::singleShot(200, this, within([this, step, wait, since, asked] {
            const int left = step.action.amount - int(since.elapsed());
            if (wait != waits || left < 250)
                return;
            // Nobody gets to see what is on a locked screen.
            bool known = true;
            if (parts.hyprland->locked(&known)) {
                if (!known)
                    peek(step, wait, since, asked);
                return;
            }
            Eyes::Request request = looking();
            request.bare = true;
            if (call.in.isValid() && !call.wide)
                request.within = call.in.geometry;
            parts.eyes->look(request, within([this, step, wait, since, asked](const Observation &observation, const QString &) {
                if (wait != waits || parts.hyprland->locked())
                    return;
                // The next picture is compared with this one.
                call.changed = call.changed || (observation.isValid() && observation.changed);
                // Without anything new on the screen there is nothing to ask, or it was asked.
                if (!observation.isValid() || !call.changed || (asked && !observation.changed)) {
                    peek(step, wait, since, asked);
                    return;
                }
                parts.decider->look(atIt(observation), 1500, within([this, step, wait, since, heard = heardSoFar()](const Decider::Seen &found) {
                    if (wait != waits)
                        return;
                    jot(DebugLog::Omargo, QStringLiteral("the small model looked whether it is there: ") + found.why);
                    if (!found.there) {
                        peek(step, wait, since, true);
                        return;
                    }
                    call.over = found.done ? heard : 0;
                    if (!step.action.words.isEmpty()) {
                        ++waits;
                        cameOtherwise(step);
                        return;
                    }
                    endWait(step, wait, QStringLiteral(", and it took no more than %1 ms").arg(since.elapsed()));
                }));
            }));
        }));
    }
    int made = 0; // How much there is to look at. One word in a search field isn't.
    QRect madeAt; // Where, in the global layout. Empty when that isn't known.
    bool madeAnywhere = false;
    Window madeIn;
    int closerLooks = 0;
    QElapsedTimer sinceLookedOver;
    // The user had something else to ask before that was over.
    bool notLookedOver = false;
    // Made for what they asked before this. It may still turn out that this wasn't for
    // Omargo, and then there is that to look at.
    bool madeBefore = false;
    // The AI is at what they asked now.
    void isAtThis() {
        notLookedOver = false;
        if (std::exchange(madeBefore, false))
            forgetMade();
    }

    void forgetMade() {
        made = 0;
        madeAt = {};
        madeAnywhere = false;
        madeIn = {};
    }
    void noteMade(const Gate::Step &step) {
        const Action &action = step.action;
        // They said yes to it, so it was sent or thrown away, and there is nothing left.
        if (nodded) {
            forgetMade();
            return;
        }
        if (!step.window.isValid() || !step.overlay.isEmpty() || Gate::isTerminal(step.window))
            return;
        const bool making = Gate::isForMaking(step.window);
        const auto at = [this](const QRectF &place) { madeAt |= place.normalized().toAlignedRect().adjusted(-1, -1, 1, 1); };
        if (action.type == Action::Drag) {
            made += making ? 2 : 1;
            at(QRectF(action.hasPosition ? action.position : QRectF(step.element.box).center(), action.end));
        } else if (action.type == Action::Type_ || action.type == Action::Choose) {
            made += making && !action.filling ? 2 : 1;
            // In a drawing the field is the whole page, or one of its tools.
            if (!making && step.focus.box.isValid())
                at(step.focus.box);
            else if (!making)
                madeAnywhere = true;
        } else if (action.type == Action::DoubleClick && making && action.hasPosition) {
            ++made;
            at(QRectF(action.position - QPointF(60, 60), QSizeF(120, 120)));
        } else if (action.type == Action::Key && making && action.keys.size() > 1) {
            ++made;
        } else {
            return;
        }
        if (madeIn.isValid() && !madeIn.isSame(step.window))
            madeAnywhere = true;
        madeIn = step.window;
    }
    // With a question before every step it would only be a nuisance, and a model on this PC
    // takes too long for it.
    bool looksOver() const { return parts.settings->checks() && parts.settings->confirm() != "always" && isRoomy(); }
    // The part of the monitor it worked in, with what is around it. Empty for all of it.
    QRect madeCloser() const {
        if (madeAnywhere || madeAt.isEmpty())
            return {};
        const QRect monitor = monitorAt(madeAt.center()).geometry;
        QRect part = madeAt.adjusted(-150, -150, 150, 150);
        part = part.united(QRect(part.center() - QPoint(450, 300), QSize(900, 600)));
        // Moved along rather than cut off at the edge.
        part.moveLeft(qMax(monitor.left(), qMin(part.left(), monitor.right() + 1 - part.width())));
        part.moveTop(qMax(monitor.top(), qMin(part.top(), monitor.bottom() + 1 - part.height())));
        part = part.intersected(monitor);
        return part.width() * qreal(part.height()) > monitor.width() * qreal(monitor.height()) * 0.6 ? QRect() : part;
    }
    Eyes::Request lookingAtIt(bool settle = false) const {
        Eyes::Request request = looking(settle);
        if (const QRect part = madeCloser(); !part.isEmpty() && request.view == "screen") {
            request.area = part;
            request.monitor = monitorAt(part.center()).name;
        }
        return request;
    }
    template <typename Function> auto whileLookingOver(Function function) {
        return [this, task = this->task, function = std::move(function)](auto &&...arguments) {
            if (task == this->task && !running && isLookingOver())
                function(std::forward<decltype(arguments)>(arguments)...);
        };
    }
    // Whether they are where it was made, and nobody else has the keyboard.
    bool isStillThere() const { return !parts.hyprland->locked() && inFront().isSame(madeIn) && !q->m_draft && voicePhase.isEmpty(); }

    void lookItOver() {
        // Of something small only when there is reason to.
        if ((made < 2 && !isDoubtful()) || leftIt || !engine || !looksOver() || !isStillThere())
            return;
        lookingOver = Watching;
        closerLooks = 0;
        follow();
        // What was let go of last still has to be drawn.
        QTimer::singleShot(250, this, whileLookingOver([this] {
            QElapsedTimer since;
            since.start();
            parts.eyes->look(lookingAtIt(), whileLookingOver([this, since](const Observation &observation, const QString &error) {
                noteLook(observation, error, since.elapsed());
                if (!observation.isValid() || !isStillThere()) {
                    leaveItAtThat(QStringLiteral("there is nothing to see of it any more"));
                    return;
                }
                saw(observation);
                sinceLookedOver.start();
                lookingOver = Asking;
                Engine::Message message;
                message.text = Tools::lookOver(!madeCloser().isEmpty());
                if (isDoubtful())
                    message.text += QStringLiteral("\n(Somebody else looked at the picture after your last step, and says: %1 See whether that is so.)").arg(whatIsDoubtful());
                message.text += "\n\n" + words();
                message.pictures = {picture()};
                jot(DebugLog::Omargo, QStringLiteral("has the AI look over what it made, now that you have the answer"));
                sinceAsked.start();
                engine->send(message);
            }));
        }));
    }
    // What came in between took no AI, or wasn't for Omargo at all.
    void goOnLookingOver() {
        if (std::exchange(notLookedOver, false))
            lookItOver();
    }
    // Whatever the user does goes first, and what they have stays as it is.
    void leaveItAtThat(const QString &why, bool goesOn = false) {
        const LookingOver was = std::exchange(lookingOver, NotAtAll);
        if (was == NotAtAll)
            return;
        jot(DebugLog::Omargo, (was == Closing ? QStringLiteral("doesn't wait for the AI's last word on that: ") : QStringLiteral("doesn't look over what it made any further: ")) + why);
        // It may take it for something that was stopped halfway.
        if (was == Closing) {
            afterwards.clear();
            parts.history->add("answer", tr("Done."));
            toldLately << QStringLiteral("(What they asked before this looked done, so Omargo told them that and didn't wait for your answer. Don't do any of it over. If something of it is missing in the picture, say so.)");
            toldLately = toldLately.mid(qMax<qsizetype>(0, toldLately.size() - 3));
        }
        if (engine && was == Closing && goesOn)
            engine->leaveAtDone(justDone + " Done.");
        else if (engine && was != Watching)
            engine->interrupt();
        if (was == Mending)
            backToTheAnswer({});
        else
            follow();
    }
    // The AI wants to do something about it. Returns whether it may.
    bool mend() {
        if (!isStillThere() || shutOut()) {
            leaveItAtThat(QStringLiteral("you are busy with something else"));
            return false;
        }
        lookingOver = Mending;
        earlier = {base, q->m_request, q->m_answer, reading, q->m_screen, false};
        ++task;
        moveOn();
        running = true;
        freshStart();
        sent = connected = true;
        if (q->m_wantsKeyboard) {
            setKeyboard(false);
            expected = true;
        }
        comeForTask();
        setStep(tr("Putting something right"));
        setState("thinking");
        return true;
    }
    // Added: what the AI says that it did.
    void backToTheAnswer(const QString &added) {
        lookingOver = NotAtAll;
        reading = earlier.reading;
        setStep({});
        set(&Assistant::m_request, earlier.request, &Assistant::requestChanged);
        setAnswer(added.isEmpty() || earlier.answer.isEmpty() ? earlier.answer + added : earlier.answer + "\n\n" + added);
        QString back = earlier.base == "problem" ? "hidden" : earlier.base;
        if (q->m_wantsKeyboard && back == "hidden")
            back = q->m_answer.isEmpty() ? "ready" : "done";
        end(back);
        if (back == "done")
            letLeave(true);
    }
    // Whether the strip came or went since it saw the windows. It wrote this for where they
    // were before that, so then it gets to see them once more, and nothing is done.
    bool movedSince(const QString &id) {
        if (!sinceMoved.isValid() || sinceMoved.elapsed() > sinceLookedOver.elapsed())
            return false;
        serving = true;
        whenPlaced(guarded([this, id] {
            look(lookingOver == Mending ? lookingAtIt() : looking(), [this, id](const Observation &observation, const QString &error) {
                if (observation.isValid())
                    saw(observation);
                answer(id, observation.isValid() ? QStringLiteral("Not done yet: the windows have moved since you saw them. Go by this picture.") : error, false, observation.isValid());
            });
        }));
        return true;
    }
    // What it calls while nobody knows of it yet. To look does no harm, and the first thing
    // it wants to do makes it a task again. Returns whether that was all.
    bool overlooks(const QString &id, const QString &name, const QJsonObject &arguments) {
        const QString called = QStringLiteral("calls %1 after %2 ms").arg("%1", QString::number(sinceAsked.isValid() ? sinceAsked.elapsed() : 0));
        if (name != "act")
            jot(DebugLog::Ai, called, {name});
        if (name == "act") {
            if (!mend())
                return true;
            if (!movedSince(id))
                return false;
            jot(DebugLog::Ai, called, {name});
            return true;
        }
        if (name != "look" || ++closerLooks > 3) {
            sinceAsked.start();
            engine->answerTool(id, {QStringLiteral("Not now: put right what is off with `act`, or answer with exactly %1.").arg(Tools::isRight()), {}}, false);
            return true;
        }
        parts.eyes->look(closerLook(arguments), whileLookingOver([this, id](const Observation &observation, const QString &error) {
            if (observation.isValid())
                saw(observation);
            sinceLookedOver.start();
            sinceAsked.start();
            engine->answerTool(id, {observation.isValid() ? words() : error, observation.isValid() ? QList<Engine::Picture>{picture()} : QList<Engine::Picture>()}, observation.isValid());
        }));
        return true;
    }

    // Of what the user said, or of an answer, since the AI answers in their
    // language. A few words don't tell, and may have been heard in the wrong one.
    void expectLanguageOf(const QString &text) {
        if (text.count(' ') < 4)
            return;
        if (const QString code = Speaker::languageOf(text); !code.isEmpty())
            parts.voice->expectLanguage(code);
    }
    // Out of the way again by itself once there was time to read it. With the
    // microphone open nobody comes to close it either.
    void letLeave(bool acted) {
        if (!leftIt && (acted || (reading && q->m_listening)) && !q->m_wantsKeyboard)
            away.start(qBound(5000, 3000 + int(q->m_answer.size()) * 60, acted ? 20000 : 60000));
    }

    void failed(Engine::Problem kind, const QString &message) {
        if (!running) {
            // They have what they asked for, so it is no problem of theirs.
            const QList<Part> rest = std::exchange(afterwards, {});
            if (lookingOver == Asking || lookingOver == Closing)
                leaveItAtThat(QStringLiteral("the AI failed"));
            sayWhatWasLost();
            afterwards = rest;
            takeTheRest();
            return;
        }
        // It had an answer already, and was only sent to look at it once more.
        if (!firstAnswer.isEmpty() && calls == callsBefore) {
            jot(DebugLog::Ai, QStringLiteral("failed when it was sent back, so its first answer stands"));
            turnFinished(QString(firstAnswer));
            return;
        }
        jot(DebugLog::Ai, QStringLiteral("failed (%1)").arg(kind == Engine::Problem::Unreachable ? QStringLiteral("out of reach") : kind == Engine::Problem::Refused ? QStringLiteral("refused") : QStringLiteral("problem %1").arg(int(kind))));
        const bool retry = kind == Engine::Problem::Unreachable || kind == Engine::Problem::Failed;
        const bool tooLong = kind == Engine::Problem::TooLong;
        const bool settings = !retry && !tooLong && kind != Engine::Problem::Refused;
        problem(message, tooLong ? "afresh" : settings ? "settings" : retry ? "retry" : "");
    }

    // Why a step wasn't done is written for the AI, which looks again and tries something
    // else. Without one the user gets to read it, and only has to know what to do. What
    // is meant for them is a sentence of its own.
    static QString forTheUser(const QString &why) {
        return !why.isEmpty() && why.at(0).isUpper() ? why : tr("Omargo wasn't sure this would go right, so it stopped there.");
    }

    void toolCall(const QString &id, const QString &name, const QJsonObject &arguments) {
        if (!running && lookingOver == Closing ? !goesOnAfterAll(id, name) : !running && (lookingOver != Asking || overlooks(id, name, arguments)))
            return;
        progress();
        certain();
        isAtThis();
        writeDown();
        written.clear();
        jot(DebugLog::Ai, QStringLiteral("calls %1 after %2 ms").arg("%1", QString::number(sinceAsked.isValid() ? sinceAsked.elapsed() : 0)), {name});
        if (lookingOver == Mending && calls >= mostToMend) {
            leaveItAtThat(QStringLiteral("it took too many steps"));
            return;
        }
        if (++calls > mostCalls) {
            engine->interrupt();
            problem(tr("This took too many steps, so Omargo stopped. To continue, press the button or say “go on”."), "goon");
            return;
        }
        if (compact.isValid()) {
            chosen << Waiting{id, name, arguments, looks};
            if (chosen.size() == 1)
                QTimer::singleShot(0, this, guarded([this] { weigh(); }));
            return;
        }
        queue << Waiting{id, name, arguments, looks};
        serve();
    }

    // The AI went on with what the user said against it, so what it calls now is its
    // answer to that. Doing that only the second time would cost them a whole turn.
    void caughtUp() { outdated = false; }

    // What isn't remembered it has to read again, and that shows in how long it takes.
    void tokensUsed(int input, int cached, int output) {
        jot(DebugLog::Ai, QStringLiteral("read %1 tokens, %2 of them remembered, and wrote %3").arg(input).arg(cached).arg(output));
    }

    void serve() {
        if (serving || queue.isEmpty() || base == "paused")
            return;
        // Those do more than the user may turn out to want.
        if (talk.on && queue.first().name != "look" && (talk.doubts || queue.first().name != "act"))
            return;
        serving = true;
        const Waiting next = queue.takeFirst();
        // To look does no harm, and the AI hears of it all the same.
        if (outdated && next.name != "look") {
            noteStep(QStringLiteral("didn't do it: the user had something to say since the AI wrote this"));
            // What came along with it goes the same way, and that is here in a moment.
            QTimer::singleShot(0, this, guarded([this, id = next.id] { reply(id, {"Not done: " + hadSomethingToSay, {}}, false); }));
            return;
        }
        // The call before it may have changed the screen, and with it what every
        // number and position means.
        const bool old = next.look != looks;
        // What it does is judged by what comes of it. The rest is the same every time.
        const QByteArray whole = next.name.toUtf8() + QJsonDocument(next.arguments).toJson(QJsonDocument::Compact);
        repeated = next.name != "act" && std::exchange(lastCall, whole) == whole ? repeated + 1 : 0;
        if (repeated >= (next.name == "look" ? mostLooks : mostUnread)) {
            stuck();
            return;
        }
        if (next.name == "act")
            startSteps(next.id, next.arguments, old);
        else if (next.name == "draw" && old && Tools::goesByPicture(next.arguments))
            reply(next.id, {tooOld(), {}}, false);
        else if (next.name == "draw")
            draw(next.id, next.arguments);
        else if (next.name == "mark" && old)
            reply(next.id, {tooOld(), {}}, false);
        else if (next.name == "mark")
            mark(next.id, next.arguments);
        else if (next.name == "look")
            lookAgain(next.id, next.arguments);
        else if (next.name == "cookies")
            keepCookies(next.id, next.arguments);
        else if (next.name == "tell_when")
            tellWhen(next.id, next.arguments, old);
        else if (next.name == "omargo")
            ownSetting(next.id, next.arguments);
        else if (++unread; !isStuck())
            reply(next.id, {QStringLiteral("There is no such tool."), {}}, false);
    }

    static QString tooOld() { return QStringLiteral("Not done: the screen is different since you wrote this. Go by the newest picture and list."); }

    void reply(const QString &id, const Engine::Message &message, bool ok) {
        serving = false;
        // What came along with it was written for a screen on which this one had
        // worked: a text meant for a field that wasn't clicked, for one.
        const QList<Waiting> others = ok ? QList<Waiting>() : std::exchange(queue, {});
        outdated = outdated && !queue.isEmpty();
        sinceAsked.start();
        engine->answerTool(id, message, ok);
        for (const Waiting &other : others)
            engine->answerTool(other.id, {QStringLiteral("Not done: the call before it went wrong."), {}}, false);
        QTimer::singleShot(0, this, guarded([this] { serve(); }));
    }

    void mark(const QString &id, const QJsonObject &arguments) {
        QString error;
        const QList<Mark> marks = Tools::marks(arguments, seen, &error);
        unread = error.isEmpty() ? 0 : unread + 1;
        // What is there stays when this makes no sense.
        if (error.isEmpty())
            showMarks(marks);
        else
            noteStep(QStringLiteral("didn't point at it: %1"), {reason(error)});
        if (isStuck())
            return;
        reply(id, {error.isEmpty() ? QStringLiteral("Drawn on the screen.") : error, {}}, error.isEmpty());
    }
    // What is drawn with a pen or in 3D, over the screen. The AI sees what became of it.
    void draw(const QString &id, const QJsonObject &arguments) {
        QString error;
        QList<Mark> before = lastDrawn();
        // They can be at another monitor by now. It goes on where it is, and in the picture in
        // which it was begun, for that is what the AI goes by.
        const bool elsewhere = !before.isEmpty() && !isHere(drawnIn);
        Tools::Drawing drawing = Tools::drawing(arguments, elsewhere ? drawnIn : seen, before, &error, {&seen, Tools::cameInto(drawn, seen), drawn.isEmpty()});
        if (elsewhere && !drawing.goesOn) {
            error.clear();
            drawing = Tools::drawing(arguments, seen, before, &error);
        }
        unread = error.isEmpty() ? 0 : unread + 1;
        if (!error.isEmpty()) {
            noteStep(QStringLiteral("didn't draw it: %1"), {reason(error)});
            if (!isStuck())
                reply(id, {"Not drawn: " + error, {}}, false);
            return;
        }
        const bool wasGone = drawn.isEmpty() && !before.isEmpty() && drawing.goesOn;
        drawn = drawing.marks;
        showsIt = !drawn.isEmpty();
        // A line under a word takes the place of nothing that was laid aside.
        if (drawing.goesOn || drawn.isEmpty() || std::any_of(drawn.begin(), drawn.end(), [](const Mark &mark) { return !mark.about; }))
            laidAside.clear();
        if (!elsewhere || !drawing.goesOn) {
            drawnIn = Observation();
            drawnIn.region = seen.region;
            drawnIn.units = seen.units;
            // Its size is enough: what was on the screen isn't kept.
            drawnIn.image = QImage(seen.image.size(), QImage::Format_Mono);
        }
        drawnIn.monitors = seen.monitors;
        // What is there already stays as it is on the screen, also when the AI sent it once more.
        newFrom = lastMark + 1;
        for (Mark &mark : drawn) {
            const auto same = std::find_if(before.begin(), before.end(), [&](const Mark &old) {
                // What sets off can be told from another place than before.
                return old.id > 0 && (old.looksLike(mark) || (drawing.goesOn && mark.shape == "model" && old.shape == "model") || (mark.id == old.id && mark.way.isValid() && mark.way.began() == 0));
            });
            mark.id = same == before.end() ? ++lastMark : std::exchange(same->id, 0);
        }
        const QStringList setOff = sendOff(wasGone);
        showMarks(pointed);
        staysUp();
        if (drawn.isEmpty()) {
            reply(id, {QStringLiteral("Cleared."), {}}, true);
            return;
        }
        const Scene model = drawn.first().shape == "model" ? Scene::read(drawn.first().model, &error) : Scene();
        const qsizetype strokes = drawn.size() - (model.isEmpty() ? 0 : 1);
        noteStep((drawing.goesOn ? QStringLiteral("went on with the drawing: now %1 strokes, %3 of them new, and %2 parts in 3D") : QStringLiteral("drew %1 strokes and %2 parts in 3D, %3 strokes of it new"))
                     .arg(strokes).arg(model.parts().size()).arg(std::count_if(drawn.begin(), drawn.end(), [this](const Mark &mark) { return mark.shape != "model" && mark.id >= newFrom; })));
        if (!setOff.isEmpty())
            noteStep(QStringLiteral("%1 things in it move").arg(setOff.size()));
        if (!drawing.trouble.isEmpty())
            noteStep(QStringLiteral("left out of the drawing: %1"), {reason(drawing.trouble.join(' '))});
        Engine::Message told{wasGone ? QStringLiteral("Back on the screen, with this in it: the user sees it now. ") : QStringLiteral("Drawn on the screen: the user sees it now. "), {}};
        told.text += QStringLiteral("It isn't part of any document. On it, by name: %1.").arg(inTheDrawing());
        if (!drawing.trouble.isEmpty())
            told.text += QStringLiteral(" Not this, though: %1 The rest is there, so put only that right, with `add`.").arg(drawing.trouble.join(' '));
        if (!drawing.changed.isEmpty())
            told.text += QStringLiteral(" Changed, as it was there already: %1.").arg(drawing.changed.join(", "));
        if (!setOff.isEmpty())
            told.text += QStringLiteral(" On its way by itself, so there is nothing to wait for or to look at: %1.").arg(setOff.join("; "));
        if (!model.isEmpty()) {
            SceneItem::Style style;
            style.font.setPixelSize(13);
            style.bare = drawn.first().way.isValid();
            told.text += style.bare ? QStringLiteral(" This is how the model looks on its way, before it turns with that.") : QStringLiteral(" This is how the model looks; it also turns.");
            told.pictures << Engine::Picture{Eyes::encoded(SceneItem::still(model, drawn.first().box.size().scaled(760, 560, Qt::KeepAspectRatio), style)), "image/jpeg"};
        }
        reply(id, told, true);
    }
    // What has a way and isn't on it yet sets off now, all of it at the same moment. Returns
    // what the AI hears of each.
    QStringList sendOff(bool again) {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        // What was stopped goes no further with what it went with.
        QList<Way> parted;
        for (Mark &mark : drawn) {
            const int id = mark.way.id();
            if (!mark.way.isValid() || id == 0)
                continue;
            const auto isIts = [id](const Mark &other) { return other.way.isValid() && other.way.id() == id; };
            auto keeps = std::find_if(drawn.begin(), drawn.end(), [&](const Mark &other) { return isIts(other) && !other.way.isStopped(); });
            if (keeps == drawn.end())
                keeps = std::find_if(drawn.begin(), drawn.end(), isIts);
            if (keeps->way.isTogether(mark.way))
                continue;
            const auto one = std::find_if(parted.begin(), parted.end(), [&mark](const Way &other) { return other.isTogether(mark.way); });
            mark.way.setId(one == parted.end() ? ++lastWay : one->id());
            if (one == parted.end())
                parted << mark.way;
        }
        QList<std::pair<Way, QStringList>> goes;
        for (Mark &mark : drawn) {
            // Of what comes back only what had left the screen comes by again.
            if (!mark.way.isValid() || (mark.way.began() > 0 && !(again && mark.way.leaves())))
                continue;
            const auto one = std::find_if(goes.begin(), goes.end(), [&mark](const auto &other) { return other.first.isTogether(mark.way); });
            // A picture can still be of the time before that it came by.
            if (mark.way.began() > 0 && mark.until < mark.way.began()) {
                mark.was = mark.way;
                mark.until = now;
                mark.anew = {};
            }
            if (one == goes.end()) {
                mark.way.begin(++lastWay, now);
                goes << std::pair(mark.way, Tools::named({mark}));
            } else {
                mark.way = one->first;
                one->second << Tools::named({mark});
            }
        }
        QStringList told;
        for (auto &[way, names] : goes) {
            names.removeDuplicates();
            QStringList over;
            for (const Monitor &monitor : std::as_const(drawnIn.monitors))
                if (way.reaches(monitor.geometry))
                    over << monitor.name;
            told << QStringLiteral("%1 (%2 on %3%4)").arg(names.mid(0, 4).join(", ") + (names.size() > 4 ? QStringLiteral(" and the rest") : QString()),
                                                       way.isEndless() ? QStringLiteral("on and on until you clear it, for half an hour at most,") : QStringLiteral("%1 seconds").arg((way.ends() - now) / 1000.0, 0, 'f', 1), over.join(" and "),
                                                       way.isEndless() ? QString() : way.leaves() ? QStringLiteral(", and then it is off the screen") : QStringLiteral(", and then it stays there"));
        }
        return told;
    }
    int lastWay = 0;
    bool isOnItsWay() const {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        return std::any_of(drawn.begin(), drawn.end(), [now](const Mark &mark) { return mark.way.isEndless() || mark.way.ends() > now; });
    }
    // When all there was has gone off the screen by itself, nothing is left to show. It isn't
    // forgotten: "again!" is what they say then.
    QTimer flown;
    bool flewOff = false;
    void waitForEnd() {
        flown.stop();
        if (drawn.isEmpty() || !std::all_of(drawn.begin(), drawn.end(), [](const Mark &mark) { return mark.way.leaves(); }))
            return;
        qint64 last = 0;
        for (const Mark &mark : std::as_const(drawn))
            last = qMax(last, mark.way.ends());
        flown.start(int(qMax<qint64>(0, last - QDateTime::currentMSecsSinceEpoch())) + 50);
    }
    void isGone() {
        if (pointed.isEmpty()) {
            flewOff = layAside();
            return;
        }
        // What points at something stays as it is.
        flewOff = putAside();
        drawn.clear();
        drawingStays.stop();
        showMarks(pointed);
    }
    QList<Mark> pointed, drawn;
    bool showsIt = false; // In this request: what was drawn before it says nothing about that.
    int lastMark = 0, newFrom = 1; // The number of the last one that was drawn, and of the first in that call.
    Observation drawnIn; // Of the picture that its places were given in, only which part of the screen it was.
    bool isHere(const Observation &picture) const { return monitorAt(seen.region.center()).geometry.contains(picture.region.center()); }
    // Nobody looks at it that long without a word, and it may lie over what they do next.
    QTimer drawingStays;
    void staysUp() {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        qint64 most = 300000;
        for (const Mark &mark : std::as_const(drawn))
            if (mark.way.isValid())
                most = qMax(most, mark.way.isEndless() ? 1800000 : mark.way.ends() - now + 60000);
        drawingStays.start(int(most));
    }
    // Out of the way of what had to be done, but a game goes on after the music was turned down.
    QList<Mark> laidAside;
    QElapsedTimer sinceAside;
    bool layAside() {
        const bool any = putAside();
        wipe();
        return any;
    }
    bool putAside() {
        QList<Mark> aside = drawn;
        aside.removeIf([](const Mark &mark) { return mark.about; });
        flewOff = false;
        if (aside.isEmpty())
            return false;
        laidAside = aside;
        sinceAside.start();
        return true;
    }
    void wipe() {
        drawingStays.stop();
        flown.stop();
        pointed.clear();
        drawn.clear();
        set(&Assistant::m_marks, QVariantList(), &Assistant::marksChanged);
    }
    QList<Mark> lastDrawn() const { return !drawn.isEmpty() ? drawn : sinceAside.isValid() && sinceAside.elapsed() < 900000 ? laidAside : QList<Mark>(); }
    QString inTheDrawing() const {
        const QStringList names = Tools::named(lastDrawn());
        return names.mid(0, 60).join(", ") + (names.size() > 60 ? QStringLiteral(" and %1 more").arg(names.size() - 60) : QString());
    }
    // So that the AI goes on with it, and doesn't begin all over.
    QString yourDrawing() const {
        if (lastDrawn().isEmpty())
            return {};
        const QString inIt = inTheDrawing();
        if (drawn.isEmpty() && flewOff)
            return QStringLiteral("\n(What you drew moved off the screen, as you had it. In it, by name: %1. To show it once more, `draw` with `add` and nothing else; what you add to that or change comes with it. A path for it is in the measure of this picture.)").arg(inIt);
        if (drawn.isEmpty()) {
            const bool moved = std::any_of(laidAside.begin(), laidAside.end(), [](const Mark &mark) { return mark.way.began() > 0; });
            return QStringLiteral("\n(What you drew went off the screen for something else. In it, by name: %1. When they go on with it, `draw` with `add` brings it back, with what you add.%2)")
                .arg(inIt, moved ? QStringLiteral(" What moved comes back where it was, but the places you give for it are still those of where you drew it; only a path is in the measure of this picture.") : QString());
        }
        // Where it is in this picture, or else in the one it was begun in.
        const bool here = isHere(drawnIn), came = !here && Tools::cameInto(drawn, seen);
        const QString went = Tools::whereItWent(drawn, here || came ? seen : drawnIn, seen.taken);
        const QString where = here ? QStringLiteral(", also in this picture")
            : came                 ? QStringLiteral(", and some of it came to this picture from another monitor. Places for what moved and for what you add are those of this picture; for what stands still on the other monitor they are those of the picture you drew it in")
                                   : QStringLiteral(", on another monitor than this picture, and its places are those of the picture you drew it in. Only a path is in the measure of this one");
        return QStringLiteral("\n(What you drew is still on the screen%2.%3 In it, by name: %1. To go on with it or change it, send only what is new or different, with `add`. When this is about something "
                              "else, clear it with `draw` and nothing in it.)")
            .arg(inIt, where, went.isEmpty() ? QString() : QStringLiteral(" What moved isn't where you drew it any more, and places for it count from where it is now: %1.").arg(went));
    }
    // What points at something goes with the request it was for. A drawing stays, for what
    // they say next is often about that.
    void clearPointing() {
        const auto points = [](const Mark &mark) { return mark.about; };
        showsIt = false;
        if (pointed.isEmpty() && std::none_of(drawn.begin(), drawn.end(), points)) {
            if (!drawn.isEmpty())
                staysUp();
            return;
        }
        drawn.erase(std::remove_if(drawn.begin(), drawn.end(), points), drawn.end());
        if (drawn.isEmpty())
            wipe();
        else
            showMarks({});
    }
    void showMarks(const QList<Mark> &marks) {
        pointed = marks;
        showsIt = showsIt || !marks.isEmpty();
        QVariantList shown;
        for (const Mark &mark : marks)
            shown << QVariantMap{{"shape", mark.shape},         {"color", mark.color},       {"x", mark.box.x()},     {"y", mark.box.y()},
                                 {"width", mark.box.width()},   {"height", mark.box.height()},
                                 {"label", mark.label},         {"number", mark.number},     {"listed", mark.listed}};
        // One stroke after the other, as it would be drawn by hand, and all of it soon.
        double length = 0;
        const auto lengthOf = [](const Mark &mark) {
            double all = 60;
            for (qsizetype i = 1; i < mark.line.size(); ++i)
                all += std::hypot(mark.line[i].x() - mark.line[i - 1].x(), mark.line[i].y() - mark.line[i - 1].y());
            return all;
        };
        // What is there already isn't drawn once more.
        const auto isNew = [this](const Mark &mark) { return mark.shape == "pen" && mark.id >= newFrom && !mark.way.isValid(); };
        for (const Mark &mark : std::as_const(drawn))
            length += isNew(mark) ? lengthOf(mark) : 0;
        const double each = qMin(0.7, 2600 / qMax(1.0, length));
        double begins = 0;
        for (const Mark &mark : std::as_const(drawn)) {
            QVariantList line;
            for (const QPoint &at : mark.line)
                line << QVariant(at);
            const double takes = isNew(mark) ? lengthOf(mark) * each : 0;
            shown << QVariantMap{{"shape", mark.shape}, {"color", mark.color}, {"x", mark.box.x()}, {"y", mark.box.y()}, {"width", mark.box.width()}, {"height", mark.box.height()},
                                 {"label", mark.label}, {"number", 0}, {"line", line}, {"thick", mark.thick}, {"closed", mark.closed}, {"filled", mark.filled}, {"straight", mark.straight},
                                 {"arrow", mark.arrow}, {"begins", qRound(begins)}, {"takes", qRound(takes)}, {"model", mark.model.toVariantMap()}, {"id", mark.id}};
            if (mark.way.isValid()) {
                QVariantMap last = shown.takeLast().toMap();
                last["way"] = QVariant::fromValue(mark.way);
                // Ways are the same when they go along the same places. This tells when it set off.
                last["since"] = QStringLiteral("%1 %2 %3").arg(mark.way.id()).arg(mark.way.began()).arg(mark.way.stopped());
                shown << last;
            }
            begins += takes;
        }
        set(&Assistant::m_marks, shown, &Assistant::marksChanged);
        waitForEnd();
        marked.clear();
        QList<Mark> all = marks;
        // A drawing stands by itself, unless it is about a place in a window.
        std::copy_if(drawn.begin(), drawn.end(), std::back_inserter(all), [](const Mark &mark) { return mark.about; });
        for (const Mark &mark : std::as_const(all))
            if (const QPoint middle = mark.box.center(); windowAt(middle, seen.windows).isValid())
                marked << Marked{middle, windowAt(middle, seen.windows)};
        markedOver = seen.overlay;
        // The picture they were made for can be a while old.
        marksCheck.start(60);
        if (marks.isEmpty())
            return;
        QStringList labels;
        for (const Mark &mark : marks)
            labels << QStringLiteral("%1 %2 at %3,%4").arg(mark.shape, mark.label, QString::number(mark.box.x()), QString::number(mark.box.y()));
        noteStep(QStringLiteral("points at %1 places: ").arg(marks.size()) + "%1", {labels.join("; ")});
    }

    // Where the marks were drawn, and in which windows as they were then.
    struct Marked {
        QPoint at;
        Window window;
    };
    QList<Marked> marked;
    QString markedOver; // A menu of the desktop.
    QTimer marksCheck;
    // A circle points at nothing once its window is gone, somewhere else or
    // under another one, or shows another page.
    void checkMarks() {
        if (q->m_marks.isEmpty())
            return;
        bool known = false;
        const QList<Monitor> monitors = parts.hyprland->monitors();
        const QList<Window> windows = parts.hyprland->windows(monitors, &known);
        const auto menu = monitors.isEmpty() || !known ? std::nullopt : markedOver.isEmpty() ? QString() : parts.hyprland->overlay();
        // They stay while nobody can tell, and that is asked again.
        if (!menu) {
            marksCheck.start(500);
            return;
        }
        const bool stale = std::any_of(marked.begin(), marked.end(), [&windows](const Marked &one) {
            const Window now = windowAt(one.at, windows);
            return !now.isSame(one.window) || now.geometry != one.window.geometry || !isSamePage(one.window.title, now.title, {});
        });
        if (stale || *menu != markedOver)
            clearPointing();
    }

    // What the user said about cookies: for every website, or for this request.
    void keepCookies(const QString &id, const QJsonObject &arguments) {
        const QString choice = arguments.value("choice").toString();
        if (!QStringList({"accept", "refuse", "ask"}).contains(choice)) {
            reply(id, {QStringLiteral("Not done: choice is accept, refuse or ask."), {}}, false);
            return;
        }
        if (!arguments.value("always").toBool()) {
            // Without this the user is still asked before anything is accepted.
            if (choice == "accept" && saidToRefuse(true)) {
                reply(id, {QStringLiteral("Not noted: the user's own words say otherwise. Go by those."), {}}, false);
                return;
            }
            cookies = choice;
            reply(id, {QStringLiteral("Noted, for this request only."), {}}, true);
            return;
        }
        // From then on Omargo agrees to something without asking. That is for the
        // user to say, and not for an AI that may have it from a page.
        if (choice == "accept" && parts.settings->cookies() != choice && !saidToAccept()) {
            cookieCall = id;
            askedFor.clear();
            askedNames.clear();
            askedIn.clear();
            askUser({Gate::Ask, "agree", tr("Always accept cookies?"), tr("On every website, from now on. You can change this in Settings.")});
            return;
        }
        keepCookies(id, choice);
    }
    // Whoever says "and don't ask me again" doesn't say no to the cookies.
    static QString withoutAsking(const QString &text) {
        static const QRegularExpression asking("\\b(don['’]?t|do not|never|without|no need to|stop)( ever)? (ask|asking|bother|bothering)\\b"
                                               "|\\bvraag( (het|dat|er|me|mij|hier|daar|om|naar|over))* (niet|nooit)\\b|\\b(niet|nooit|zonder)( (meer|weer|steeds|te))* vragen\\b",
                                               QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
        return QString(text).remove(asking);
    }
    static bool deniesSomething(const QString &text) {
        static const QRegularExpression no("\\b(no|not|never|cannot|without|except|unless|only|\\w+n['’]t|dont|nee|niet|nooit|geen|zonder|behalve|tenzij|alleen|enkel"
                                           "|nein|nicht|nie|niemals|keine?|ohne|nur|non|ne|pas|jamais|sans|seulement|nunca|sin|sólo|solo|mai|senza|não|nem|sem|só)\\b",
                                           QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
        return no.match(text).hasMatch();
    }
    // Also in what may have been said to somebody else: it only makes Omargo ask.
    // Closely: a sentence that plainly says yes to them may have a "not" about something else.
    bool saidToRefuse(bool closely) const {
        static const QRegularExpression refuse("\\b(refus\\w*|reject\\w*|declin\\w*|deny|block\\w*|necessary|essential|weiger\\w*|geweigerd|afwijz\\w*|afgewezen"
                                               "|wijs\\b.*\\baf|blokkeer\\w*|noodzakelijke?|essentiële|ablehn\\w*|notwendige\\w*|rechaz\\w*|rifiut\\w*|recus\\w*)\\b",
                                               QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption),
            about("cookie|\\b(accept|accepteer|agree|allow|akzept|accett|acept|aceit|toestaan|akkoord)", QRegularExpression::CaseInsensitiveOption), end("[.!?;\\n]");
        for (const Part &part : said)
            for (const QString &sentence : withoutAsking(part.text).split(end))
                if (refuse.match(sentence).hasMatch() || (about.match(sentence).hasMatch() && deniesSomething(sentence) && !(closely && saysYesToThem(sentence))))
                    return true;
        return false;
    }
    // "Accept the cookies, no need to sign in". Taking a no for a yes costs a safeguard, and a
    // yes for a no only a question. So nothing may be denied before it, and behind it only what
    // is known to be about something else. "Accept the cookies it needs" isn't one either.
    static bool saysYesToThem(const QString &sentence) {
        static const QRegularExpression::PatternOptions loose = QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption;
        static const QRegularExpression comma("[,:]|\\b(and|but|en|maar)\\b", loose),
            yes("^(yes |ja |please |just |then |dan |gewoon )*((only |just )?accept( only| just)?( all)?( (the|any|their|its))?|accepteer( gewoon| alleen)?( (alle|de))?) cookies( (there|for me|please|then|daar|dan|hoor|alsjeblieft))*$", loose),
            other("^(no need to |nothing (else|more)$|(verder|anders) niets?$|(het|dat) maakt (me|mij) niets? uit$"
                  "|(don['’]?t|do not|never) (open|click|press|sign|log|go|buy|order|send|play|watch|download|subscribe)\\b|(open|klik|druk|log|ga|koop|bestel|stuur|speel|kijk|download) (nergens|niet|niets|nooit)\\b)", loose),
            again("cookie|\\b(accept|accepteer|agree|akkoord|allow|toestaan|them|those|these|ones|ze|die|deze)", loose);
        bool said = false;
        for (const QString &one : sentence.split(comma, Qt::SkipEmptyParts)) {
            const QString clause = one.simplified();
            if (!said && yes.match(clause).hasMatch())
                said = true;
            else if (deniesSomething(clause) && (!said || !other.match(clause).hasMatch() || again.match(clause).hasMatch()))
                return false;
        }
        return said;
    }
    // In so many words, so that they needn't be asked once more. With a "not" to it,
    // whatever that is about, they are.
    bool saidToAccept() const {
        static const QRegularExpression accept("\\b(accept\\w*|accepteer\\w*|agree|allow|akzept\\w*|accett\\w*|acept\\w*|aceit\\w*|toestaan|akkoord)\\b", QRegularExpression::CaseInsensitiveOption),
            always("\\b(always|every ?(time|where|site|website)|altijd|overal|elke (keer|site|website)|immer|überall|toujours|partout|siempre|sempre)\\b",
                   QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
        return !saidToRefuse(false) && std::any_of(said.begin(), said.end(), [](const Part &part) {
            return !part.overheard && accept.match(part.text).hasMatch() && always.match(part.text).hasMatch() && !deniesSomething(withoutAsking(part.text));
        });
    }
    void keepCookies(const QString &id, const QString &choice) {
        cookies.clear();
        parts.settings->setCookies(choice);
        // It knows now, so the conversation needn't begin again for it.
        instructed = instructions(engine->manner());
        record("step", choice == "accept" ? tr("Cookies: always accept") : choice == "refuse" ? tr("Cookies: always refuse") : tr("Cookies: ask each time"));
        jot(DebugLog::Omargo, QStringLiteral("keeps what to do about cookies"));
        reply(id, {QStringLiteral("Kept, for every website from now on. Go on with what you were doing, and mention in your answer that it can be changed in Settings."), {}}, true);
    }
    QString cookies;
    QString cookieCall; // Waits for the user's answer.

    // What the AI wants to know or change about Omargo itself.
    void ownSetting(const QString &id, const QJsonObject &arguments) {
        if (putsOff([this, id, arguments] { ownSetting(id, arguments); }))
            return;
        const QString setting = arguments.value("setting").toString();
        if (setting.isEmpty()) {
            reply(id, {own.described(), {}}, true);
            return;
        }
        if (setting == "settings_window") {
            emit q->settingsRequested();
            reply(id, {QStringLiteral("The Settings window is open. Tell the user where in it to look. What is in it is for them to change, not for you."), {}}, true);
            return;
        }
        // A mark is about what they say went wrong, and not about how that is put here
        // or what else could be heard.
        const OwnSettings::Change change = own.change(setting, setting == "mark" ? theirs(said) : arguments.value("value").toVariant().toString());
        if (!change.isPossible() || change.already || change.title.isEmpty()) {
            changeOwn(id, change);
            return;
        }
        wanted = change;
        wantedBy = id;
        askedFor.clear();
        askedNames.clear();
        askedIn.clear();
        askUser({Gate::Ask, "settings", change.title, change.detail});
    }
    void changeOwn(const QString &id, const OwnSettings::Change &change) {
        if (putsOff([this, id, change] { changeOwn(id, change); }))
            return;
        if (!change.isPossible() || change.already) {
            jot(DebugLog::Omargo, QStringLiteral("leaves its own setting %1 as it is: %2").arg(OwnSettings::names().contains(change.setting) ? change.setting : QStringLiteral("(unknown)"), "%1"),
                {change.isPossible() ? QStringLiteral("it is like that already") : change.why});
            reply(id, {change.isPossible() ? "Nothing to change, it is like that already: " + change.say : "Not changed: " + change.why, {}}, change.isPossible());
            return;
        }
        // After these the AI of this request isn't there any more, or has to forget
        // what it saw and heard. So there is nobody left to tell the user.
        if (change.setting == "ai" || change.setting == "sees" || change.setting == "voice_goes_to") {
            engine->interrupt();
            tell(change);
            changeOwn(change);
            return;
        }
        changeOwn(change);
        // Another model can be on another server, and that ended it.
        if (!running) {
            tell(change);
            return;
        }
        if (change.setting != "answer_aloud" || change.value != "on")
            changedOwn = change.say;
        setAnswer(asItIs(change.say));
        const bool later = change.setting == "model" || change.setting == "fast_mode";
        reply(id, {(later ? QStringLiteral("Changed. It counts from the user's next request; this one ends as it began.") : QStringLiteral("Changed, from now on."))
                       + QStringLiteral(" They can't see it, so say what is different in a few words."), {}}, true);
    }
    // Written down like anything else it does.
    void changeOwn(const OwnSettings::Change &change) {
        // For now, which is no setting. What was heard already is still answered.
        if (change.setting == "listening" && change.value == "off") {
            noteStep(QStringLiteral("stops listening because the AI was asked to: %1"), {change.say});
            q->listen(false);
            return;
        }
        const bool marks = change.setting == "mark", logged = isLogged();
        const QString note = QStringLiteral("changed its own setting %1 to %2").arg(change.setting, "%1");
        // The last line, when it is the debug log that ends here.
        if (!marks)
            noteStep(note, {change.value});
        own.make(change);
        if (!marks && !logged)
            noteStep(note, {change.value});
        record("step", change.say);
        // The AI hears of what it did last, and not of where the user follows that.
        if (!marks && change.setting != "presentation")
            noteDeed(change.say, {});
    }
    QString withMeanwhile(const QString &answer) const { return meanwhile.isEmpty() ? answer : answer + "\n\n" + asItIs(meanwhile); }
    // For who said it in so many words that no AI was needed. That it talks back
    // again it says aloud, for that shows that it does, and also why it can't.
    // Above it comes what they have to know as well.
    void tell(const OwnSettings::Change &change, const QString &above = {}) {
        const QString words = change.isPossible() ? change.say : change.why;
        setAnswer(above.isEmpty() ? asItIs(words) : above + "\n\n" + asItIs(words));
        reading = true;
        if (!change.isPossible() || change.setting == "answer_aloud")
            sayAloud(words);
        setKeyboard(false);
        end("done");
        const int least = change.isPossible() ? 4000 : qBound(6000, 3000 + int(words.size()) * 60, 20000);
        away.start(above.isEmpty() ? least : qBound(least, 3000 + int(q->m_answer.size()) * 60, 60000));
        goOnLookingOver();
    }
    OwnSettings::Change changeOwn(const Instant::Command &command) {
        const OwnSettings::Change change = command.setting == "presentation" ? own.presentation(command.value) : own.change(command.setting, command.value);
        if (!change.isPossible()) {
            parts.history->add("answer", change.why);
            jot(DebugLog::Omargo, QStringLiteral("can't change its own setting %1: %2").arg(command.setting, "%1"), {change.why});
        } else if (!change.already) {
            changeOwn(change);
            // The AI, if it goes on with the same conversation, hears of it.
            if (change.setting != "mark" && change.setting != "presentation") {
                ownDeeds << lastDeed;
                ownDeeds = ownDeeds.last(qMin<qsizetype>(mostDeeds, ownDeeds.size()));
            }
        }
        return change;
    }

    Eyes::Request closerLook(const QJsonObject &arguments, bool *onlyFront = nullptr) {
        Eyes::Request request = looking();
        const QString usual = std::exchange(request.monitor, {});
        const QString monitor = arguments.value("monitor").toString();
        // The user decides how much there is to see.
        const bool onlyInFront = request.view == "window" && !monitor.isEmpty();
        for (const Monitor &candidate : std::as_const(seen.monitors))
            if (!onlyInFront && candidate.name.compare(monitor, Qt::CaseInsensitive) == 0)
                request.monitor = candidate.name;
        if (request.monitor.isEmpty() || request.monitor == monitorAt(seen.region.center()).name) {
            request.area = Tools::area(arguments, seen);
            // The rest of the monitor that is already in view, not another.
            if (!request.area.isEmpty() && request.view == "screen")
                request.monitor = monitorAt(request.area.center()).name;
        }
        if (request.monitor.isEmpty())
            request.monitor = usual;
        if (onlyFront)
            *onlyFront = onlyInFront;
        return request;
    }
    void lookAgain(const QString &id, const QJsonObject &arguments) {
        bool onlyInFront = false;
        const Eyes::Request request = closerLook(arguments, &onlyInFront);
        look(request, [this, id, onlyInFront, isWhole = request.area.isEmpty()](const Observation &observation, const QString &error) {
            // There is something to look at then.
            if (observation.isValid() && observation.changed)
                repeated = 0;
            if (observation.isValid())
                saw(observation);
            const QString outcome = !observation.isValid() ? error : onlyInFront ? QStringLiteral("The user shows only the window in front.") : QString();
            // A page may have come up by now. Of a part of the screen only the AI can tell.
            if (observation.isValid() && isWhole && !isRoomy()) {
                answerWithDoubts(id, outcome.isEmpty() ? QStringList() : QStringList(outcome), true, false);
                return;
            }
            if (observation.isValid())
                notRight = {};
            answer(id, outcome, observation.isValid(), observation.isValid());
        });
    }

    Monitor monitorAt(const QPoint &point) const {
        for (const Monitor &monitor : seen.monitors)
            if (monitor.geometry.contains(point))
                return monitor;
        return {};
    }

    // Tells the model how it went, with the screen as it is now.
    void answer(const QString &id, const QString &outcome, bool ok, bool looked) {
        call = {};
        // The user may have taken over while this was being looked at.
        if (base == "paused") {
            parked = {id, outcome};
            return;
        }
        if (!late.isEmpty()) {
            lookAfterwards(id, outcome.isEmpty() ? QStringList() : QStringList(outcome));
            return;
        }
        setState("thinking");
        progress();
        // Without a new picture the old one would pass for how it is now.
        if (!looked) {
            reply(id, {outcome, {}}, false);
            return;
        }
        const QString text = outcome.isEmpty() ? words() : outcome + "\n\n" + words();
        reply(id, {text, {picture()}}, ok);
    }

    // The user has been busy here since.
    void lookAfterwards(const QString &id, QStringList told) {
        told << std::exchange(late, {});
        look(looking(), [this, id, told](const Observation &observation, const QString &error) {
            if (observation.isValid())
                saw(observation);
            // They may have put it right themselves.
            if (observation.isValid() && !isRoomy()) {
                answerWithDoubts(id, told, false, false);
                return;
            }
            notRight = {};
            answer(id, told.join('\n') + (observation.isValid() ? QString() : '\n' + error), false, observation.isValid());
        });
    }

    // — Steps —

    void startSteps(const QString &id, const QJsonObject &arguments, bool old) {
        // One part is no plan, and says that the one there was is over.
        if (const QStringList plan = Tools::plan(arguments); plan.isEmpty() && !arguments.value("plan").toArray().isEmpty())
            forgetPlan();
        else
            setPlan(plan, arguments.value("part").toVariant().toInt());
        // Until all of it went as it should.
        wentWell = q->m_planDone.value(q->m_planPart).toBool();
        partWent(false);
        QString error;
        const QList<Action> steps = Tools::actions(arguments, seen, &error, parts.binds);
        if (old && (steps.isEmpty() || std::any_of(steps.begin(), steps.end(), [](const Action &step) {
                return step.element > 0 || step.hasPosition || step.awaited || step.window.startsWith("0x");
            }))) {
            noteStep(QStringLiteral("didn't do it: the screen is different since the AI wrote this"));
            reply(id, {tooOld(), {}}, false);
            return;
        }
        keepOut(steps);
        for (qsizetype i = 0; i < steps.size(); ++i)
            jot(DebugLog::Ai, QStringLiteral("  wants %1 of %2: ").arg(i + 1).arg(steps.size()) + "%1" + aboutStep(steps[i]), {inLog(steps[i])});
        if (!error.isEmpty())
            noteStep(QStringLiteral("didn't understand all of that: %1"), {reason(error)});
        if (steps.isEmpty()) {
            ++unread;
            if (!isStuck())
                reply(id, {error, {}}, false);
            return;
        }
        unread = 0;
        // Not even once: a miss is a press on something else.
        if (!engine->manner().points && std::any_of(steps.begin(), steps.end(), [](const Action &step) {
                return step.type == Action::Drag || (step.hasPosition && step.usesPointer() && step.type != Action::Hover && step.type != Action::Scroll);
            })) {
            if (++guesses > 1) {
                engine->interrupt();
                const QVariantMap tuning = parts.providers->current().value("tuning").toMap();
                const QString what = tr("What this needs isn't among the controls that the app names, and") + ' ';
                // It was found out since this conversation began, which goes on as it was.
                if (tuning.value("points").toBool())
                    problem(what + tr("in this conversation the model may not press at a place in a picture yet. Start over, and it may."), {});
                else
                    problem(what + (tuning.contains("tried") ? tr("this model misses too often to press at a place in a picture. Another model may do better.")
                                                             : tr("this model hasn't shown yet that it can press at a place in a picture. “%1” in Settings finds that out.")
                                                                   .arg(tuning.value("automatic").toBool() ? tr("Find the best settings") : tr("Compare"))), "settings");
                return;
            }
            noteStep(QStringLiteral("didn't do it: this model isn't trusted with a place in the picture"));
            reply(id, {QStringLiteral("Not done: give the number of an element from the list, not a position. When what you need isn't in the list, tell the user that."), {}}, false);
            return;
        }
        qsizetype opens = opened.size();
        for (const Action &step : steps)
            didMore |= step.type == Action::Open ? ++opens > 1 : step.type != Action::Wait;
        call = {};
        call.id = id;
        call.steps = steps;
        call.open = true;
        // The steps before a wrong one are fine; the model hears about the rest.
        if (!error.isEmpty())
            call.say = error;
        note = arguments.value("note").toString().simplified().left(80);
        startWhenFree();
    }
    QString note;

    // — A model that is stuck —

    void gotSomewhere() {
        unread = inVain = repeated = 0;
        triedInVain.clear();
        lastCall.clear();
    }
    void stuck() {
        engine->interrupt();
        const bool own = parts.providers->current().value("kind") == "local";
        const QString what = own ? tr("This model got stuck: it keeps sending the same thing, and nothing comes of it. Say it in other words or in smaller parts, or choose another model.")
                                 : tr("The AI got stuck: it keeps sending the same thing, and nothing comes of it. Say it in other words or in smaller parts.");
        const bool doubtful = own && isDoubtful();
        if (doubtful)
            noteDoubts();
        problem(doubtful ? what + "\n\n" + tr("By the looks of it this isn't right yet: %1").arg(quotedParts(notRight.wrong + notRight.missing)) : what, own ? "settings" : "retry", what);
    }
    // Whether that was once too often.
    bool isStuck() {
        if (unread < mostUnread && inVain < mostInVain)
            return false;
        stuck();
        return true;
    }
    // What a call comes down to, whatever it says about it.
    static QByteArray gist(const QList<Action> &steps) {
        QStringList all;
        for (const Action &step : steps)
            all << Tools::report(step) + QStringLiteral(" %1 %2 %3 %4 %5 %6").arg(step.element).arg(step.position.x()).arg(step.position.y()).arg(step.end.x()).arg(step.end.y()).arg(step.text);
        return all.join('\n').toUtf8();
    }

    // To know this screen by, as far as it can be told from another one. It stays in memory.
    static QByteArray pointIn(const Observation &seen) {
        if (!seen.isValid() || seen.print.isEmpty())
            return {};
        QCryptographicHash hash(QCryptographicHash::Sha256);
        const auto add = [&hash](const QString &text) { hash.addData((text + QChar(0)).toUtf8()); };
        hash.addData(seen.print);
        add(seen.overlay);
        for (const Window &window : seen.windows)
            if (window.onScreen)
                add(window.address + window.title);
        for (const Element &element : seen.elements)
            add(element.role + QChar(0) + element.name + QChar(0) + element.value + QStringLiteral(" %1 %2 %3").arg(int(element.checked)).arg(int(element.enabled)).arg(int(element.focused)));
        return hash.result();
    }

    // Whoever is typing to Omargo right now finishes that first.
    void startWhenFree() {
        if (interjecting || !voicePhase.isEmpty())
            held = true;
        else
            startActing();
    }

    void instantly(const Instant::Command &command) {
        if (command.own == "stop") {
            const QString was = q->m_awaited;
            q->stop();
            stopLookingOut(was);
            return;
        }
        if (command.own == "fullscreen" || command.own == "lock" || command.own == "screenshot" || command.own == "record") {
            onTheDesktop(command);
            return;
        }
        if (command.own == "setting") {
            const bool talking = parts.speaker && parts.speaker->speaking();
            const OwnSettings::Change change = changeOwn(command);
            // What it was reading out is there to read, now that they didn't hear the end.
            const bool unheard = earlier.base == "done" && (earlier.cutOff || (talking && !parts.speaker->speaking()));
            if (unheard)
                set(&Assistant::m_request, earlier.request, &Assistant::requestChanged);
            tell(change, unheard ? earlier.answer : QString());
            return;
        }
        if (command.own == "bar" || (command.own == "hide" && strip && q->m_listening)) {
            end("ready");
            if (command.value != "back") {
                q->putAway();
            } else if (q->m_listening) {
                invite(focusedMonitor());
                q->hide();
            } else {
                q->show();
            }
            return;
        }
        if (!command.own.isEmpty()) {
            end("ready");
            if (command.own == "clear")
                q->startOver();
            if (command.own == "settings")
                emit q->settingsRequested();
            q->hide();
            return;
        }
        // Its settings are theirs to close as well, and no button is pressed for it.
        if (const Window own = command.actions.size() == 1 && command.actions[0].type == Action::CloseWindow ? byAddress(command.actions[0].window, parts.hyprland->knownWindows().value_or(QList<Window>())) : Window();
            own.appClass == "omargo" && !isSidebar(own)) {
            emit q->ownWindowDone(own.title);
            did(command.say);
            return;
        }
        call = {};
        call.steps = command.actions;
        call.say = command.say;
        call.instant = call.open = true;
        note = command.say;
        // Nobody looked, but which windows there are is known.
        Observation now;
        now.windows = parts.hyprland->windows();
        if (!now.windows.isEmpty() && now.windows.first().onScreen)
            now.window = now.windows.first();
        saw(now);
        // Ctrl+V isn't for a password field, and Ctrl+C ends what runs in the
        // terminal of an editor.
        if (command.actions.value(0).keys.size() > 1 && !Gate::isTerminal(now.window))
            doubt = Check;
        startActing();
    }

    // Asked of the desktop itself: the keys for it are the user's to change, and
    // those Omargo presses never set off a shortcut.
    void onTheDesktop(const Instant::Command &command) {
        QString error;
        if (command.own == "screenshot") {
            const bool was = strip;
            end("ready");
            q->hide();
            // Without the panel in it, and with the windows where they stay.
            QTimer::singleShot(was && !strip ? windowsMoveFor : 150, this, [this] {
                QString error;
                if (running || parts.apps->use(Apps::TakeScreenshot, &error))
                    return;
                uninvited = true;
                q->show();
                uninvited = false;
                problem(error, {});
            });
            return;
        }
        setState("acting");
        setStep(command.say);
        setKeyboard(false);
        if (command.own == "lock") {
            noteDeed(command.say, {});
            if (parts.apps->use(Apps::LockScreen, &error))
                waitForLock(command.say, 40);
            else
                problem(error, {});
            return;
        }
        if (command.own == "record") {
            if (!parts.recorder) {
                problem(tr("Omargo knows no program on this PC that records the screen."), {});
                return;
            }
            // It is done or it isn't, also when they said "wait" meanwhile.
            parts.recorder->run(command.value, guarded([this, command, asked = said.size()](const Recorder::Outcome &outcome) {
                if (said.size() > asked) {
                    if (!reach())
                        return;
                    sendRequest(outcome.ok ? QStringLiteral("(Omargo has already done this part itself: %1. %2)").arg(command.say, recorded(command.value, outcome))
                                           : QStringLiteral("(%1: not done, because %2)").arg(command.say, outcome.error), false);
                    return;
                }
                if (outcome.ok) {
                    noteDeed(command.say, {});
                    did(recorded(command.value, outcome));
                } else if (outcome.already) {
                    did(outcome.error, true);
                } else {
                    problem(outcome.error, {});
                }
            }));
            return;
        }
        const auto windows = parts.hyprland->knownWindows();
        if (!windows) {
            problem(noAnswer(), QStringLiteral("retry"));
            return;
        }
        const Window window = windows->value(0);
        const QString front = window.address;
        if (const Gate::Verdict verdict = pointingAt(window); verdict.answer == Gate::Refuse) {
            record("refused", verdict.title, window.appClass, command.say);
            noteStep(QStringLiteral("refused this in %1: ").arg(appOf(window)) + "%1", {command.say});
            problem(verdict.title + ' ' + verdict.detail, {}, verdict.title);
            return;
        }
        if (parts.hyprland->dispatch("hl.dsp.window.fullscreen({ mode = \"fullscreen\", window = " + Hyprland::quoted("address:" + front) + " })", &error)) {
            noteDeed(command.say, window);
            did(command.say);
        } else {
            problem(error, {});
        }
    }

    static QString recorded(const QString &own, const Recorder::Outcome &outcome) {
        if (own != "record stop")
            return tr("The screen is being recorded. Say “stop the screen recording” when you are done.");
        return outcome.file.isEmpty() ? tr("The recording has stopped, and is still being saved.") : tr("The recording is saved: %1").arg(QString(outcome.file).replace(QRegularExpression("^" + QRegularExpression::escape(QDir::homePath()) + "(?=/)"), "~"));
    }

    // Saying that the screen is locked when it isn't is the worst thing to get
    // wrong here. Hyprland has no event for it, so this asks for a few seconds.
    void waitForLock(const QString &say, int more) {
        bool known = true;
        if (parts.hyprland->locked(&known) && known)
            did(say);
        else if (more == 0)
            problem(tr("The screen didn't lock. Lock it yourself before you walk away."), {});
        else
            QTimer::singleShot(100, this, guarded([this, say, more] { waitForLock(say, more - 1); }));
    }

    void did(const QString &say, bool known = false) {
        noteStep(QStringLiteral("did it: %1"), {say});
        if (!known && !lastDeed.what.isEmpty()) {
            lastDeed.what = say;
            ownDeeds << lastDeed;
            ownDeeds = ownDeeds.last(qMin<qsizetype>(mostDeeds, ownDeeds.size()));
        }
        setAnswer(withMeanwhile(say));
        reading = !meanwhile.isEmpty();
        end("done");
        away.start(reading ? 4000 : 1400);
        goOnLookingOver();
    }

    void startActing() {
        moveOn();
        acted = true;
        cutShort = false;
        layAside();
        setState("acting");
        setStep(note);
        following = true;
        keepOut(call.steps);
        sinceStep.start();
        setKeyboard(false);
        stillAt = parts.hyprland->cursor().value_or(stillAt);
        stillTries = 0;
        nowhereSince.invalidate();
        still.start(letGo.isValid() ? qMax<qint64>(25, letsGoIn - letGo.elapsed()) : 25);
    }

    // Somebody who is still moving the mouse goes first.
    void waitForStillness() {
        if (!running || !call.open)
            return;
        const std::optional<QPoint> now = parts.hyprland->cursor();
        // Nobody can tell whether they are, which isn't the same as that they aren't.
        if (!now) {
            if (!nowhereSince.isValid())
                nowhereSince.start();
            if (nowhereSince.elapsed() > 800)
                standStill(noAnswer());
            else
                still.start(40);
            return;
        }
        nowhereSince.invalidate();
        if ((*now - stillAt).manhattanLength() <= 3) {
            nextStep();
            return;
        }
        stillAt = *now;
        if (++stillTries > 200)
            pause();
        else
            still.start(40);
    }

    void nextStep() {
        if (!running || !call.open || base == "paused")
            return;
        if (q->m_wantsKeyboard || !voicePhase.isEmpty()) {
            held = true;
            return;
        }
        if (call.next >= call.steps.size()) {
            finishSteps({}, true);
            return;
        }
        if (call.corrected) {
            finishSteps(hadSomethingToSay, false);
            return;
        }
        if (shutOut(true))
            return;
        if (parts.hands->pointerKnown()) {
            const std::optional<QPoint> now = parts.hyprland->cursor();
            if (!now) {
                still.start(40);
                return;
            }
            if ((*now - parts.hands->lastPosition()).manhattanLength() > 40) {
                pause();
                return;
            }
        }
        takePointer();
        setState("acting");
        progress();
        splitLines();
        if (!foundFile())
            return;
        const Action action = call.steps[call.next];
        maybeInMenu = false;
        if (leaveSidebar() || (action.type == Action::Open && !touched && opened.isEmpty() && returnToCaller())) {
            QTimer::singleShot(60, this, within([this] { nextStep(); }));
            return;
        }
        // One that has no number yet is looked for first.
        if (action.awaited && action.element == 0) {
            findAwaited(action);
            return;
        }
        ++q->m_stepCount;
        setStep(inHand(action));
        sayUpcoming();

        // Letting some time go by is about no window.
        const auto there = action.type == Action::Wait && action.words.isEmpty() ? parts.hyprland->windows() : windowsForStep();
        if (!there)
            return;
        const QList<Window> windows = *there;
        const Window front = !windows.isEmpty() && windows.first().onScreen ? windows.first() : Window();
        if (action.type == Action::Enter || action.type == Action::Choose || action.type == Action::Verify) {
            fillIn(action, front);
            return;
        }
        // There is no picture to compare with when nobody looked.
        if (action.usesPointer() && (action.element > 0 || action.hasPosition) && !call.instant) {
            if (!isInTheWay(action))
                approach(action, windows);
            return;
        }
        // A menu over the windows has the keyboard, whatever is under it.
        const bool pressing = action.type == Action::Type_ || action.type == Action::Key;
        const bool wasMenu = !overlay.isEmpty();
        const std::optional<QString> menu = pressing ? parts.hyprland->keysOverlay() : QString();
        if (!menu) {
            standStill(noAnswer());
            return;
        }
        setOverlay(*menu);
        // The yes was for something in a menu that the question closed.
        if (isApproved() && wasMenu && overlay.isEmpty() && !isForTheDesktop(action)) {
            finishSteps(menuClosed(), false);
            return;
        }
        const bool types = pressing && overlay.isEmpty();
        if (types && newFront && !front.isSame(keyboard)) {
            if (!front.isValid() || byAddress(front.address, seen.windows).isValid()) {
                finishSteps(QStringLiteral("first look which window is in front now."), false);
                return;
            }
            newFront = false;
            keyboard = front;
        }
        if (types && front.isValid() && !front.isSame(keyboard) && !byAddress(front.address, seen.windows).isValid()) {
            finishSteps(QStringLiteral("a new window came to the front. Look at it first."), false);
            return;
        }
        if (types && !keyboard.isValid() && front.isValid() && seen.isValid() && !isForTheDesktop(action)) {
            finishSteps(QStringLiteral("no window in the picture has the keyboard, but one on another monitor. Click in the window you mean, or focus it, and then type."), false);
            return;
        }
        if (types && keyboard.isValid() && !front.isSame(keyboard)) {
            // The pointer passing over another window can take the keyboard
            // there. Text never goes to a window it isn't meant for.
            if (refocused || !byAddress(keyboard.address, windows).isValid()) {
                finishSteps(QStringLiteral("another window has the keyboard."), false);
                return;
            }
            refocused = true;
            --q->m_stepCount;
            parts.hyprland->dispatch("hl.dsp.focus({ window = " + Hyprland::quoted("address:" + keyboard.address) + " })");
            parts.hands->forgetPointer();
            QTimer::singleShot(60, this, within([this] { nextStep(); }));
            return;
        }
        refocused = false;
        // What is filled in goes to its own field and nowhere else: the page may
        // have given another one the keyboard since the step before.
        if (types && action.filling && action.field > 0 && !std::exchange(call.checked, false)) {
            --q->m_stepCount;
            const qint64 rest = clicked.isValid() ? 60 - clicked.elapsed() : 0;
            QTimer::singleShot(qMax<qint64>(0, rest), this, within([this, front, field = action.field] { askField(front, field); }));
            return;
        }
        if (types && doubt != Sure && !(std::exchange(anywhere, false) && isHarmless(action))) {
            --q->m_stepCount;
            // Picking a name in a list puts the keyboard in the message box, a
            // moment after the click.
            const qint64 rest = clicked.isValid() ? 160 - clicked.elapsed() : 0;
            if (rest > 0)
                QTimer::singleShot(rest, this, within([this] { nextStep(); }));
            else
                findFocus(front);
            return;
        }
        // Only in a sheet a whole table is one text.
        if (action.type == Action::Type_ && action.text.contains('\t') && !(types && focus.isSheet())) {
            if (action.text.count('\t') > Tools::mostTabs) {
                finishSteps(QStringLiteral("that has too many tabs in it for anything but a spreadsheet's cells. Click the cell where it starts, and then type."), false);
                return;
            }
            --q->m_stepCount;
            const QList<Action> pieces = Tools::atTabs(action);
            call.steps.removeAt(call.next);
            for (qsizetype i = 0; i < pieces.size(); ++i)
                call.steps.insert(call.next + i, pieces[i]);
            nextStep();
            return;
        }
        // The one field it is for lies under it.
        if (call.compact && action.type == Action::Type_ && !overlay.isEmpty()) {
            finishSteps(QStringLiteral("a menu opened over the window."), false);
            return;
        }
        if (call.compact && action.type == Action::Type_ && !std::exchange(call.checked, false)) {
            --q->m_stepCount;
            const qint64 rest = clicked.isValid() ? 60 - clicked.elapsed() : 0;
            QTimer::singleShot(qMax<qint64>(0, rest), this, within([this, front, field = action.field] { makeSure(front, field, 4); }));
            return;
        }
        // Any other text for a field as well, only that an app which doesn't tell
        // is taken at its word: something may have come up at the click.
        // Ctrl+A would select all of something else.
        if (const Element *field = (action.type == Action::Type_ || action.type == Action::Key) && !action.filling && !call.compact && overlay.isEmpty() ? seen.known(action.field) : nullptr;
            field && field->editable && !std::exchange(call.checked, false)) {
            --q->m_stepCount;
            makeSure(front, action.field, 3, true);
            return;
        }
        // A shortcut works on the window in front, and that has to be the one that the yes
        // was for. The user may have looked something up in another one meanwhile.
        const bool onFront = action.window.isEmpty() && (action.type == Action::Shortcut || action.type == Action::Key || action.type == Action::CloseWindow || action.type == Action::MoveWindow);
        if (isApproved() && onFront && !types && overlay.isEmpty() && askedWindow.isValid() && !front.isSame(askedWindow)) {
            const Window meant = std::exchange(askedWindow, {});
            if (!byAddress(meant.address, windows).isSame(meant) || !parts.hyprland->focusInPlace(meant.address) || parts.hyprland->front() != meant.address) {
                finishSteps(QStringLiteral("another window is in front than when the user was asked."), false);
                return;
            }
            --q->m_stepCount;
            parts.hands->forgetPointer();
            QTimer::singleShot(60, this, within([this, meant] {
                const auto windows = windowsForStep();
                if (!windows)
                    return;
                if (windows->value(0).isSame(meant))
                    nextStep();
                else
                    finishSteps(QStringLiteral("another window is in front than when the user was asked."), false);
            }));
            return;
        }
        Gate::Step step;
        step.action = action;
        step.window = action.window.isEmpty() ? front : byAddress(action.window, windows);
        step.focus = pressing && !types ? Element() : focus;
        step.overlay = overlay;
        step.typed = typedAt(step.window);
        step.agreed = agreed;
        // What has the keyboard can be a part of the field, without its name.
        if (const Element *field = action.type == Action::Type_ && types ? seen.known(action.field) : nullptr)
            step.element = *field;
        step.seen = types ? seenAtFocus : QString();
        step.unread = types && lookedAround && seenAtFocus.isEmpty();
        if (types && !lookedAround && Gate::needsContext(step))
            step.seen = wordsAround(step.focus);
        if (!action.window.isEmpty() && !action.window.startsWith("workspace:") && !step.window.isValid()) {
            finishSteps(QStringLiteral("that window is gone."), false);
            return;
        }
        // Another window can have got its address since.
        if (const Window meant = byAddress(action.window, seen.windows); meant.isValid() && !meant.isSame(step.window)) {
            finishSteps(QStringLiteral("that window is gone."), false);
            return;
        }
        if (const Element *meant = seen.known(action.element); action.type == Action::Type_ && meant && meant->editable && isElsewhere(*meant, front)) {
            finishSteps(QStringLiteral("something else has the keyboard now. Click the field you mean, and then type."), false);
            return;
        }
        if (types && !lookedAround && Gate::needsContext(step) && !saysEnough(step.seen) && parts.reader->available()) {
            --q->m_stepCount;
            lookAround(step);
            return;
        }
        judge(step, {});
    }

    // Somebody who talks while it works has to see that they were heard, or they say it
    // again and again. Not what was said: it may have been for somebody else.
    void sayHeard() {
        q->m_howFar.clear();
        set(&Assistant::m_heardMore, true, &Assistant::heardMoreChanged);
        heardFor.start(3000);
    }

    // — What they mean by what they say while it is at work —

    // Only the first word told a correction from more work, and not everybody begins with "no".
    // A question about how it goes had the AI stop to answer it. The small model hears the
    // difference in a tenth of a second. Until then nothing is held up, and without an answer
    // it goes as it always did. In each other's turn, or a later word would overtake an earlier.
    QList<Part> sorting;
    // To tell whether they said anything since.
    qsizetype heardSoFar() const { return said.size() + sorting.size(); }
    bool isToBeSorted(const Part &part) const {
        return !part.meant && (!sorting.isEmpty() || !Instant::beginsWithNo(part.text)) && engine && sent && (base == "thinking" || base == "acting") && !talk.on && (!sorting.isEmpty() || (parts.decider && parts.decider->isFor(part.text)));
    }
    void sortFirst(const Part &part) {
        sorting << part;
        noteWhere(&sorting.last());
        if (sorting.size() == 1)
            sortNext();
    }
    void sortNext() {
        const auto done = [this, guard = QPointer<Assistant>(q), round = ++sorted](Decider::Meant meant, const QString &why) {
            // They said stop, and that goes for this as well.
            if (!guard || round != sorted || sorting.isEmpty())
                return;
            jot(DebugLog::Omargo, QStringLiteral("the small model about what was said while it works: ") + why);
            Part part = sorting.takeFirst();
            part.meant = meant;
            // When the task is over by now, there is nothing left to stop, and the rest is a
            // request like any other.
            if (running || !part.overheard || Instant::isAddressed(part.text) || (meant != Decider::Meant::Talk && meant != Decider::Meant::Stop))
                take(part);
            if (round == sorted && !sorting.isEmpty())
                sortNext();
        };
        const Part &part = sorting.first();
        if (!parts.decider || !parts.decider->isFor(part.text)) {
            done(Decider::Meant::Unsure, QStringLiteral("not asked"));
            return;
        }
        // A keyring that waits for its password takes as long as they do, and behind this
        // may be a "no, not that one".
        QTimer::singleShot(longestSorting, this, [done] { done(Decider::Meant::Unsure, QStringLiteral("no answer in time")); });
        parts.decider->sort(theirs(said).isEmpty() ? textOf(said) : theirs(said), part.text, done);
    }
    static constexpr int longestSorting = 800;
    int sorted = 0;
    void forgetSorting() {
        sorting.clear();
        ++sorted;
    }

    // The AI goes on with its work, for Omargo knows this itself.
    void sayHowFar(bool aloud) {
        const int steps = q->m_stepCount;
        const QString part = q->m_plan.value(q->m_planPart), now = base == "acting" ? q->m_step : QString();
        const QString far = !part.isEmpty() ? tr("Part %1 of %2, not done yet").arg(q->m_planPart + 1).arg(q->m_plan.size())
            : steps > 0                     ? (steps == 1 ? tr("One step done, and not finished yet") : tr("%1 steps done, and not finished yet").arg(steps))
                                            : tr("I have only just begun");
        q->m_howFar = far;
        emit q->heardMoreChanged();
        heardFor.start(5000);
        if (aloud && parts.speaker && parts.speaker->available() && parts.settings->speaks())
            parts.speaker->say(far + ". " + (!part.isEmpty() ? part : now));
    }

    // Which part of which plan the AI is at, from 1. It says the plan once, and may leave
    // out either. Like what comes next, this is for the panel alone.
    void setPlan(const QStringList &plan, int part) {
        const QStringList now = plan.isEmpty() ? q->m_plan : plan;
        const int at = part > 0 ? part - 1 : plan.isEmpty() || plan == q->m_plan ? q->m_planPart : 0;
        const int within = qBound(0, at, qMax(0, int(now.size()) - 1));
        if (now == q->m_plan && within == q->m_planPart)
            return;
        // What was done stays done in a plan that became a different one.
        QVariantList done;
        for (const QString &one : now)
            done << q->m_planDone.value(q->m_plan.indexOf(one)).toBool();
        q->m_planDone = done;
        q->m_plan = now;
        q->m_planPart = within;
        emit q->planChanged();
    }
    // The last call for a part tells how it went: a try that failed may be made good.
    bool wentWell = false; // Before the call that is under way.
    void partWent(bool well) {
        if (q->m_planPart >= q->m_planDone.size() || q->m_planDone[q->m_planPart].toBool() == well)
            return;
        q->m_planDone[q->m_planPart] = well;
        emit q->planChanged();
    }
    void forgetPlan() {
        if (q->m_plan.isEmpty())
            return;
        q->m_plan.clear();
        q->m_planDone.clear();
        q->m_planPart = 0;
        emit q->planChanged();
    }

    // What the user reads while a step is done. The AI's own words for it say what it is
    // good for; "Click “New”" and the pauses in between are only how.
    QString inHand(const Action &action) const {
        const bool idles = action.type == Action::Wait && action.words.isEmpty() && action.gone.isEmpty();
        return !note.isEmpty() ? note : idles && !q->m_step.isEmpty() ? q->m_step : Tools::inWords(action, seen);
    }

    // For the panel alone: it goes to no log, nor to anything else that asks how far
    // Omargo is.
    void sayUpcoming() {
        QStringList next;
        if (parts.settings->showsNext() && !call.instant && !call.corrected && call.steps.size() > call.next + 1)
            next = Tools::upcoming(call.steps, call.next, seen, keyboard, parts.settings->privateApps(), [this](const QString &target) {
                const App app = Apps::isPlace(target) ? App() : parts.apps->find(target);
                Window window;
                window.appClass = app.windowClass;
                const QString name = Labels::shown(app.name, 30);
                return !app.isValid() || Gate::isPrivate(window, parts.settings->privateApps()) ? QString() : name;
            });
        set(&Assistant::m_upcomingActions, next, &Assistant::upcomingActionsChanged);
    }

    static bool isForTheDesktop(const Action &action) {
        return action.type == Action::Key && (action.keys.contains("super") || action.keys.value(0).startsWith("XF86"));
    }

    // What was typed in an earlier menu of that name isn't in this one.
    void setOverlay(const QString &name) {
        if (!name.isEmpty() && name != overlay)
            typed.remove(name);
        overlay = name;
    }

    // A menu of the desktop over the windows gets every click, while the list is
    // of the window under it and a place may be from before it was there.
    bool isInTheWay(const Action &action) {
        const auto menu = menuForStep();
        if (!menu)
            return true;
        setOverlay(*menu);
        const bool byPlace = action.element == 0;
        if (overlay == seen.overlay ? byPlace || overlay.isEmpty() : overlay.isEmpty() && !byPlace)
            return false;
        // One that the step before closed takes a moment to fade away.
        if (!overlay.isEmpty() && call.next > 0 && call.fading++ < 6) {
            --q->m_stepCount;
            QTimer::singleShot(60, this, within([this] { nextStep(); }));
            return true;
        }
        if (opensAgain(action))
            return true;
        finishSteps(overlay.isEmpty()         ? isApproved() ? menuClosed() : QStringLiteral("the menu that lay over the windows is gone. Look first.")
                    : overlay != seen.overlay ? QStringLiteral("a menu or panel of the desktop came up over the windows. Look at it first.")
                                              : QStringLiteral("a menu or panel of the desktop lies over that window. Choose in it by x and y, or close it first with Escape."), false);
        return true;
    }

    // What a form is filled in with goes to the window it was read from, and
    // only while that has the keyboard.
    void fillIn(const Action &action, const Window &front) {
        if (!front.isSame(seen.window)) {
            finishSteps(QStringLiteral("another window is in front now."), false);
            return;
        }
        const auto menu = menuForStep();
        if (!menu)
            return;
        if (!menu->isEmpty()) {
            finishSteps(QStringLiteral("a menu opened over the window."), false);
            return;
        }
        overlay.clear();
        // The letters of a choice go to whatever has the keyboard, like any text.
        if (action.type == Action::Choose && !std::exchange(call.checked, false)) {
            --q->m_stepCount;
            askField(front, action.element);
            return;
        }
        Gate::Step step;
        step.action = action;
        step.window = front;
        if (const Element *field = seen.known(action.element); field && action.type != Action::Verify)
            step.element = *field;
        if (action.type == Action::Choose) {
            if (!focus.choices.isEmpty())
                step.element.choices = focus.choices;
        }
        judge(step, {});
    }

    void enterField(const Gate::Step &step) {
        const Element *field = seen.known(step.action.element);
        if (!field) {
            finishSteps(QStringLiteral("it isn't in the list any more."), false);
            return;
        }
        parts.eyes->enter(*field, step.window, within([this, step, closedList = field->role == "dropdown" && !field->editable](const Element &now) {
            if (now.isValid() && (now.password || !now.enabled)) {
                finishSteps(now.password ? QStringLiteral("it is for a password: leave it to the user.") : QStringLiteral("it is disabled now."), false);
                return;
            }
            if (now.isValid()) {
                keyboard = step.window;
                focus = now;
                seenAtFocus.clear();
                lookedAround = newFront = false;
                doubt = Sure;
                typed[step.window.address].clear();
                stepDone(step);
            } else if (closedList) {
                finishSteps(QStringLiteral("the app doesn't let Omargo choose from this list by name. Click it, and click the choice in what opens."), false);
            } else {
                // Then the way a user gets there. Such an app takes a moment to give
                // the field the keyboard, so it is asked before anything goes in.
                call.steps[call.next].type = Action::Click;
                call.steps[call.next].risk.clear(); // That was asked about already.
                for (qsizetype i = call.next + 1; i < call.steps.size() && call.steps[i].filling
                                                  && (call.steps[i].type == Action::Key || call.steps[i].type == Action::Type_); ++i)
                    call.steps[i].field = step.action.element;
                --q->m_stepCount;
                nextStep();
            }
        }));
    }

    // The app picks what begins with what is typed, while the list stays closed.
    void choose(const Gate::Step &step) {
        Action letters = step.action;
        letters.type = Action::Type_;
        doingIn = step.window;
        perform(letters, {}, {}, within([this, step] { chosenYet(step, 8); }));
    }
    void chosenYet(const Gate::Step &step, int tries) {
        parts.eyes->again({focus}, step.window, within([this, step, tries](const QList<Element> &now) {
            const Element list = now.value(0);
            if (list.isValid() && Tools::holds(list, step.action.text))
                stepDone(step);
            else if (tries > 1)
                QTimer::singleShot(40, this, within([this, step, tries] { chosenYet(step, tries - 1); }));
            else
                finishSteps(QStringLiteral("the list shows %1. Click it, and click the choice in what opens.").arg(Tools::quoted(list.contents(), 60)), false);
        }));
    }

    // Reads every field back. Some take a moment to show what they were given.
    void readBack(const Gate::Step &step, int tries) {
        QList<Element> fields;
        for (const auto &[id, words] : step.action.expected)
            if (const Element *field = seen.known(id))
                fields << *field;
        parts.eyes->again(fields, step.window, within([this, step, tries, fields](const QList<Element> &now) {
            QStringList wrong, begun;
            bool waits = false; // For the keyboard to leave it.
            for (const auto &[id, words] : step.action.expected) {
                const auto field = std::find_if(now.begin(), now.end(), [id](const Element &element) { return element.isValid() && element.id == id; });
                bool begins = false;
                if (field == now.end()) {
                    wrong << QStringLiteral("%1 can't be read back").arg(id);
                } else if (!Tools::holds(*field, words, &begins)) {
                    const QString there = field->contents();
                    // With the same beginning it is the end that tells what is wrong.
                    const bool atTheEnd = there.size() > 80 && there.left(80) == words.left(80);
                    wrong << (words == "on" || words == "off" ? QStringLiteral("%1 is %2").arg(id).arg(field->checked ? "on" : "off")
                              : atTheEnd ? QStringLiteral("%1 ends with %2").arg(id).arg(Tools::quoted(there.right(80), 80))
                                         : QStringLiteral("%1 holds %2").arg(id).arg(Tools::quoted(there, 80)));
                    waits = waits || (field->focused && field->role == "number field");
                } else if (begins) {
                    begun << QStringLiteral("only the beginning of %1 can be read back").arg(id);
                }
            }
            if (wrong.isEmpty()) {
                stepDone(step, begun.isEmpty() ? QString() : ", but " + begun.join(", "));
            } else if (waits && wrong.size() == 1 && tries == 4 && (q->m_wantsKeyboard || !voicePhase.isEmpty())) {
                // The key would go to the panel. It is read back once more after that.
                held = true;
            } else if (waits && wrong.size() == 1 && tries == 4) {
                // Many programs only take a number once the keyboard leaves its field.
                Action tab;
                tab.type = Action::Key;
                tab.keys = Input::parseCombination("Tab");
                tab.amount = 1;
                doingIn = step.window;
                perform(tab, {}, {}, within([this, step, tries] {
                    doubt = Lost;
                    readBack(step, tries - 1);
                }));
            } else if (tries > 1)
                QTimer::singleShot(50, this, within([this, step, tries] { readBack(step, tries - 1); }));
            else
                finishSteps(QStringLiteral("it was filled in, but %1.").arg((wrong + begun).join(", ")), false);
        }));
    }

    // A step such as Tab took the keyboard out of the field that text is for. An
    // app may name a part of the field, or what is around it, so only one that
    // lies clear of it is another.
    bool isElsewhere(const Element &meant, const Window &front) const {
        return !front.isSame(seen.window)
            || (focus.isValid() && !focus.box.isEmpty() && (focus.bus != meant.bus || focus.path != meant.path) && !focus.box.intersects(meant.box));
    }

    // What the tree says next to a button, for an "OK" that doesn't say what it
    // agrees to. Only for one that was there when somebody looked: the words of
    // a dialog that came up since aren't among them.
    QString wordsAround(const Element &button) const {
        const auto same = [&](const Element &element) { return element.name == button.name && element.box == button.box; };
        const QList<Element> all = seen.elements + seen.beyond;
        if (!button.isValid() || std::none_of(all.begin(), all.end(), same))
            return {};
        QStringList words;
        for (const Element &element : all)
            if ((element.role == "text" || element.role == "heading") && element.box.intersects(button.box.adjusted(-500, -300, 500, 40)))
                words << element.name;
        return words.join('\n');
    }
    // A whole sentence in the tree says enough. Reading the picture as well
    // takes another half second.
    static bool saysEnough(const QString &words) {
        static const QRegularExpression sentence("(\\w+\\W+){3,}\\w+\\s*[.?!？。]", QRegularExpression::UseUnicodePropertiesOption);
        return sentence.match(words).hasMatch();
    }

    void lookAround(const Gate::Step &step) {
        parts.eyes->inspect(seen, step.focus.box.center(), step.focus, step.window, covering(step.focus.box.center()),
                            within([this](const Eyes::Inspection &found) {
            parts.reader->readDialog(found.dialog, within([this](const QString &words) {
                seenAtFocus = (wordsAround(focus) + '\n' + words).trimmed();
                lookedAround = true;
                nextStep();
            }));
        }));
    }

    // "Open my shopping list" means the file that goes by that name. The Gate then
    // judges the file itself.
    bool foundFile() {
        Action &action = call.steps[call.next];
        if (action.type != Action::Open || Apps::isPlace(action.text) || parts.apps->find(action.text).isValid())
            return true;
        QStringList files = parts.apps->filesCalled(action.text);
        if (files.size() == 1)
            action.text = files.first();
        if (files.size() < 2)
            return true;
        const qsizetype more = files.size() - 8;
        files = files.mid(0, 8);
        for (QString &file : files)
            if (file.startsWith(QDir::homePath() + '/'))
                file = '~' + file.mid(QDir::homePath().size());
        finishSteps(QStringLiteral("there are several of that name, the newest first: %1%2. Open the one that is meant by its whole path, or ask the user which.")
                        .arg(files.join(", "), more > 0 ? QStringLiteral(" and %1 more").arg(more) : QString()), false);
        return false;
    }

    // Between the lines of a form the keyboard goes somewhere else, so there it
    // is one line at a time. In a document it is just text.
    void splitLines() {
        Action &action = call.steps[call.next];
        const qsizetype enter = action.text.indexOf('\n');
        action.softLines = action.type == Action::Type_ && focus.isValid() && hasLines(focus) && Gate::sendsOnEnter(keyboard, focus);
        if (action.type != Action::Type_ || enter < 0 || enter + 1 >= action.text.size() || action.text.contains('\t') || Gate::isTerminal(keyboard)
            || (focus.isValid() ? hasLines(focus) : action.text.count('\n') > 2))
            return;
        Action rest = action;
        rest.text = action.text.mid(enter + 1);
        rest.element = 0;
        if (!rest.filling)
            rest.field = 0;
        action.text.truncate(enter + 1);
        call.steps.insert(call.next + 1, rest);
    }

    // Letters make a list jump to what begins with them, and a space presses a
    // button. After F2 or Tab a text is for a field, which can take a moment to open.
    bool isNoPlaceForText(const Element &element) const {
        static const QSet<QString> roles{"list item", "tree item", "row", "icon", "button", "toggle button", "link", "tab"};
        const Action &action = call.steps[call.next];
        if (action.type != Action::Type_ || action.filling || call.compact || element.editable || !roles.contains(element.role) || Gate::isTerminal(keyboard))
            return false;
        qsizetype before = call.next - 1;
        while (before >= 0 && call.steps[before].type == Action::Wait)
            --before;
        return before >= 0 && (call.steps[before].type == Action::Key || call.steps[before].type == Action::Shortcut);
    }

    // For this key it doesn't matter which field has the keyboard.
    bool isHarmless(const Action &action) const {
        static const QSet<QString> keys{"Escape", "Tab", "ISO_Left_Tab", "Up", "Down", "Left", "Right", "Home", "End", "Page_Up", "Page_Down", "Prior", "Next",
                                        "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F9", "F10", "F11", "F12"};
        static const QSet<QString> arrows{"Up", "Down", "Left", "Right"};
        const QStringList with = action.keys.mid(0, action.keys.size() - 1);
        if (action.type != Action::Key || action.keys.isEmpty())
            return false;
        // In a drawing these move what is selected a little.
        if (arrows.contains(action.keys.last()) && Gate::isForDrawing(keyboard))
            return !with.contains("super");
        return keys.contains(action.keys.last()) && (with.isEmpty() || with == QStringList{"shift"});
    }

    void findFocus(const Window &window, int tries = 5, bool patient = false) {
        parts.eyes->focused(window, within([this, window, tries, patient](const Element &element, bool slow) {
            // A key that writes nothing, takes nothing away and agrees to nothing needs only the
            // right window. What is typed after it still waits for a field.
            if (!element.isValid() && doubt == Lost && isHarmless(call.steps.value(call.next))) {
                focus = {};
                anywhere = true;
                nextStep();
                return;
            }
            if (!element.isValid() && doubt == Lost && !Gate::isTerminal(keyboard)) {
                if (slow && !patient)
                    findFocus(window, tries, true);
                else
                    finishSteps(slow ? QStringLiteral("this app is too slow to say which field has the keyboard now. Wait a moment, click the field you mean, and then type.")
                                     : QStringLiteral("this app doesn't say which field has the keyboard now. Click the field you mean, and then type."), false);
                return;
            }
            if (element.isValid() && isNoPlaceForText(element)) {
                if (tries > 1)
                    QTimer::singleShot(80, this, within([this, window, tries, patient] { findFocus(window, tries - 1, patient); }));
                else
                    finishSteps(QStringLiteral("no field opened: the %1 %2 still has the keyboard, and would take the letters for something else. Look what the key did. "
                                               "To find something in a list by typing, make the text the first step of a call.").arg(element.role, Tools::quoted(element.name, 60)), false);
                return;
            }
            // Nothing to say, so it is still the field that got a yes.
            if (!element.isValid() && !approved.isEmpty()) {
                doubt = Sure;
                nextStep();
                return;
            }
            // A yes was for the field that had the keyboard then.
            if (element.name != focus.name || element.bus != focus.bus || element.path != focus.path)
                approved.clear();
            focus = element;
            if (element.isValid())
                seenAtFocus.clear();
            lookedAround = false;
            doubt = Sure;
            nextStep();
        }), patient);
    }

    // Asks the app itself whether the field that was chosen has the keyboard, and
    // nothing is typed as long as it doesn't say so. With trust, only as long as it
    // says that something else has it.
    void askField(const Window &front, int field) {
        const Element *meant = seen.known(field);
        if (!meant) {
            finishSteps(QStringLiteral("it isn't in the list any more."), false);
            return;
        }
        // Most often it has it, and to ask one field is quicker than to look for it.
        parts.eyes->again({*meant}, front, within([this, front, field](const QList<Element> &now) {
            const Element element = now.value(0);
            if (element.isValid() && element.focused)
                hasKeyboard(element);
            else
                makeSure(front, field, 4);
        }));
    }
    void hasKeyboard(const Element &element) {
        // A yes was for the field that had the keyboard then.
        if (element.name != focus.name || element.bus != focus.bus || element.path != focus.path)
            approved.clear();
        focus = element;
        doubt = Sure;
        call.checked = true;
        nextStep();
    }
    void makeSure(const Window &front, int field, int tries, bool trust = false, bool patient = false) {
        parts.eyes->focused(front, within([this, front, field, tries, trust, patient](const Element &element, bool slow) {
            const Element *meant = seen.known(field);
            const bool same = meant && element.isValid()
                && ((!element.path.isEmpty() && element.bus == meant->bus && element.path == meant->path) || (element.editable && element.box.intersects(meant->box)));
            // A short request is only for an empty field, and it was that before.
            if (same && call.compact && !element.value.trimmed().isEmpty() && element.value != element.name) {
                finishSteps(QStringLiteral("something was written in that field in the meantime."), false);
            } else if (same) {
                hasKeyboard(element);
            } else if (trust && meant && (!element.isValid() || element.box.isEmpty() || element.box.intersects(meant->box))) {
                call.checked = true;
                nextStep();
            } else if (!element.isValid() && slow) {
                // Asking the same again gets no other answer, but more time may.
                if (patient)
                    finishSteps(QStringLiteral("the app is too slow to say whether this field has the keyboard."), false);
                else
                    makeSure(front, field, 1, trust, true);
            } else if (tries > 1) {
                QTimer::singleShot(80, this, within([this, front, field, tries, trust] { makeSure(front, field, tries - 1, trust); }));
            } else if (trust) {
                finishSteps(QStringLiteral("something else has the keyboard now. Click the field you mean, and then type."), false);
            } else {
                finishSteps(element.isValid() ? QStringLiteral("something else has the keyboard now.") : QStringLiteral("the app doesn't say that this field has the keyboard."), false);
            }
        }), patient);
    }

    // One line of a drawing begins at the end of the one before, and that is there since.
    bool isDrawnOn(const QPoint &place) const {
        for (int i = 0; i < call.next && i < call.steps.size(); ++i) {
            const Action &line = call.steps[i];
            if (line.type != Action::Drag || !line.hasPosition)
                continue;
            const QPointF way = line.end - line.position, off = place - line.position;
            const double length = QPointF::dotProduct(way, way), along = length > 0 ? qBound(0.0, QPointF::dotProduct(off, way) / length, 1.0) : 0;
            const QPointF nearest = off - along * way;
            // As much as is looked at around it.
            if (QPointF::dotProduct(nearest, nearest) <= 60 * 60)
                return true;
        }
        return false;
    }

    // To the target, and meanwhile a close look at what is there now: the
    // screen may have changed since the model saw it.
    void approach(const Action &action, const QList<Window> &windows, const Element &brought = {}) {
        const Element *meant = brought.isValid() ? &brought : seen.element(action.element);
        if (!meant && seen.elementOutOfView(action.element)) {
            bringToView(action);
            return;
        }
        if (!meant && !action.hasPosition) {
            finishSteps(QStringLiteral("it isn't there any more."), false);
            return;
        }
        const QPoint point = meant ? meant->box.center() : action.position.toPoint();
        const auto changed = [&](const QPoint &at) {
            const Window now = windowAt(at, windows), then = windowAt(at, seen.windows);
            // Another window below it only makes it lower, and what is in it stays where
            // it was. Whether it looks the same at that spot is seen to after this.
            const bool stayed = now.geometry.topLeft() == then.geometry.topLeft() && now.geometry.width() == then.geometry.width();
            // Where the strip went, Hyprland may still have to give its place away.
            return stirred.contains(at) || !now.isSame(then) || !stayed;
        };
        const Window now = windowAt(point, windows);
        const bool drags = action.type == Action::Drag;
        // Nobody looks at the end of a drag again.
        const auto moved = [&](const QPoint &at) { return changed(at) || windowAt(at, windows).geometry != windowAt(at, seen.windows).geometry; };
        if (changed(point) || (drags && moved(action.end.toPoint()))) {
            finishSteps(isApproved() && askedOn.role == "menu item" ? menuClosed() : QStringLiteral("the windows there changed since the picture was taken."), false);
            return;
        }
        // The controls are those of the window in front, which another one can
        // still lie over.
        // A menu of an X11 app is a window of its own.
        if (meant && !now.isSame(seen.window) && !(now.xwayland && now.pid == seen.window.pid)) {
            finishSteps(QStringLiteral("another window lies over it."), false);
            return;
        }
        const Window end = drags ? windowAt(action.end.toPoint(), windows) : now;
        // What is off limits isn't read or pointed at either, nor under a menu:
        // some of those let a click through beside them.
        for (const Window &touched : {now, end}) {
            if (pointingAt(touched).answer != Gate::Refuse)
                continue;
            Gate::Step there;
            there.window = touched;
            there.action = action;
            judge(there, point, end);
            return;
        }
        parts.eyes->inspect(seen, point, meant ? *meant : Element(), overlay.isEmpty() ? now : Window(), covering(point),
                            within([this, action, point, now, end, windows, brought = brought.isValid(), meant = meant ? *meant : Element()](const Eyes::Inspection &found) {
            if (hasVanished(found)) {
                reopen(action);
                return;
            }
            QPoint place = point;
            if (found.element.isValid() && meant.isValid())
                place = found.element.box.center();
            if (place != point && !windowAt(place, windows).isSame(now)) {
                finishSteps(QStringLiteral("it moved behind another window."), false);
                return;
            }
            if (found.element.isValid() && meant.isValid()) {
                // A bar that stays put lies over what scrolls under it, which the
                // list doesn't tell. In the middle of the page nothing does.
                if (found.over && !found.element.path.isEmpty() && action.type != Action::Scroll && action.type != Action::Hover) {
                    if (brought)
                        finishSteps(QStringLiteral("%1 lies over it there.").arg(found.over->isEmpty() ? QStringLiteral("something else") : Tools::quoted(*found.over, 60)), false);
                    else
                        bringToView(action);
                    return;
                }
            } else if (meant.isValid() && !brought && !meant.path.isEmpty() && isRoomy() && scrolledSince) {
                // An earlier step scrolled it out of view.
                bringToView(action);
                return;
            } else if (!found.same && !(action.type == Action::Drag && isDrawnOn(place)) && (found.element.role != "cell" || cellIn(action.target) != found.element.name) && (place != insisted || found.crop.isNull())) {
                // A cell has its own name, whatever was typed around it since. And
                // the second time it asks for the same spot it gets it: some
                // things, such as a video, never look the same twice.
                insisted = place;
                finishSteps(QStringLiteral("it looks different there now."), false);
                return;
            }
            looksTheSame = found.same;
            Gate::Step step;
            step.action = action;
            step.window = now;
            step.element = found.element.isValid() ? found.element : meant;
            step.focus = focus;
            step.overlay = overlay;
            maybeInMenu = found.menu && !found.menu->isValid();
            if (!overlay.isEmpty()) {
                step.window = {};
                step.window.appClass = overlay;
                step.focus = {};
            } else if (found.menu && found.menu->isValid()) {
                // It hangs over whatever is there, and belongs to the app in front.
                step.window = seen.window;
                step.element = *found.menu;
            }
            const bool presses = action.type != Action::Hover && action.type != Action::Scroll;
            const bool context = Gate::needsContext(step), named = step.element.isValid() && !step.element.name.isEmpty() && (found.element.isValid() || found.menu) && !maybeInMenu;
            // Next to it as it was in the list, before the page moved.
            const Element *listed = seen.known(action.element);
            const QString around = (context || Labels::isLeaving(step.element.name)) && listed ? wordsAround(*listed) : QString();
            step.seen = around;
            if (!presses || (named && (!context || saysEnough(around))) || !parts.reader->available()) {
                judge(step, place, end);
                return;
            }
            // Nothing but the model says what is there, so the words are read
            // from the picture. The pointer is on its way meanwhile.
            const bool asks = Gate::needsDialog(step);
            auto both = std::make_shared<int>(asks ? 3 : 2);
            auto words = std::make_shared<Reader::Found>();
            auto question = std::make_shared<QString>();
            const auto go = within([this, both, words, question, step, place, end, context, asks] {
                if (--*both > 0)
                    return;
                Gate::Step complete = step;
                complete.dialog = *question;
                complete.seen = words->around;
                complete.unread = (context || asks) && question->isEmpty();
                complete.at = words->at;
                complete.clear = words->clear;
                complete.close = words->close;
                judge(complete, place, end);
            });
            const auto know = [words, go, around](Reader::Found read) {
                read.around = (around + '\n' + read.around).trimmed();
                *words = read;
                go();
            };
            // An "OK" is about all that is around it. Of anything else only its own
            // name counts, which is at the place that is pressed: when what is meant
            // moved a little, that is no longer the middle of the picture.
            if (context)
                parts.reader->readDialog(found.dialog, [know, question](const QString &read) {
                    *question = read;
                    know({{}, read, {}});
                });
            else
                parts.reader->readAt(found.crop, found.at + (place - point) * step.window.scale, know);
            if (asks)
                parts.reader->readDialog(found.dialog, [question, go](const QString &read) {
                    *question = read;
                    go();
                });
            Action hover;
            hover.type = Action::Hover;
            perform(hover, place, {}, go);
        }));
    }

    // The click that opened what may be a menu, for as long as that is still open.
    void rememberOpener(const Gate::Step &step) {
        const Action &action = step.action;
        if (action.type == Action::Wait || action.type == Action::Hover)
            return;
        opener = {};
        // Only one that nobody has to be asked about is done a second time.
        const Gate::Rules rules{"risky", parts.settings->privateApps()};
        if (action.type == Action::Shortcut && action.own.isEmpty() && action.amount == 1 && seen.overlay.isEmpty() && Gate::judge(step, rules).answer == Gate::Go)
            opener = {action, step.window, {}, {}, {}};
        if ((action.type == Action::Click || action.type == Action::RightClick) && step.overlay.isEmpty() && step.window.isValid() && step.element.role != "menu item"
            && Gate::judge(step, rules).answer == Gate::Go)
            opener = {action, step.window, step.element, pressedAt, seen};
    }

    bool isApproved() const { return !approved.isEmpty() && approvedStep == call.next; }
    // The line in a menu of the desktop that got a yes is lit up by then, as the pointer is
    // on it, and is read a little differently for that. It is the same one when it is at
    // the same place, and says the same but for a letter or two. When nothing of it can be
    // read, it has to look as it did.
    bool isSameRow(const Gate::Step &step, const Gate::Verdict &verdict) const {
        if (!isApproved() || step.overlay.isEmpty() || !step.action.usesPointer() || step.overlay != askedIn || verdict.title != asked.title)
            return false;
        // What could not be read when they were asked, they know by what the AI called it.
        const QString row = rowOf(step);
        return row.isEmpty() ? looksTheSame : Labels::readsTheSame(row, askedRow.isEmpty() ? step.action.target : askedRow);
    }
    // The question leaves out what may be an icon, and so a number of one digit.
    bool isOtherRow(const Gate::Step &step) const {
        const QString row = step.overlay.isEmpty() || !step.action.usesPointer() ? QString() : rowOf(step);
        return !row.isEmpty() && !askedRow.isEmpty() && !Labels::readsTheSame(row, askedRow);
    }
    // With the number at the end of it, which alone would be too little to go by.
    static QString rowOf(const Gate::Step &step) {
        static const QRegularExpression last("\\d+\\W*$");
        const QString number = last.match(step.at).captured();
        return step.clear.isEmpty() || number.isEmpty() || step.clear.endsWith(number) ? step.clear : step.clear + ' ' + number;
    }
    static QString menuClosed() {
        return QStringLiteral("the user said yes, but a menu closes when they are asked, and Omargo couldn't choose the same thing in it afterwards. Nothing was chosen. "
                              "See how things are now; when there is another way to do this, such as a key or a button, take that.");
    }

    // The user said yes to this step, and the menu they said yes in isn't there now.
    bool hasVanished(const Eyes::Inspection &found) const {
        if (!isApproved())
            return false;
        // An app that names nothing has no menu to look for, but the question closed
        // the one that a right click opened.
        if (askedOn.role != "menu item")
            return askedOn.role.isEmpty() && opener.action.type == Action::RightClick;
        const Element there = found.menu ? *found.menu : found.element;
        if (askedOn.name.isEmpty())
            return !found.menu && there.role != askedOn.role;
        return there.role != askedOn.role || there.name != askedOn.name;
    }

    // The question took the keyboard, and that closes a menu. Omargo opens it once
    // more in the same way. The yes counts for the one thing in it of that name,
    // and only when the question would read the same: see judge().
    void reopen(const Action &action) {
        const Opener from = std::exchange(opener, {});
        const auto there = windowsForStep();
        if (!there)
            return;
        const QList<Window> windows = *there;
        const Window front = windows.value(0);
        // Then it wasn't that click that opened it.
        const bool wasThere = std::any_of(from.seen.elements.begin(), from.seen.elements.end(),
                                          [this](const Element &element) { return element.role == askedOn.role && element.name == askedOn.name; });
        if (askedOn.name.isEmpty() || wasThere || call.reopened || !from.window.isValid() || !front.isSame(from.window) || front.geometry != from.window.geometry
            || !windowAt(from.place, windows).isSame(front) || parts.hyprland->overlay() != QString()) {
            finishSteps(menuClosed(), false);
            return;
        }
        call.reopened = true;
        parts.eyes->inspect(from.seen, from.place, from.element, front, covering(from.place),
                            within([this, action, from, front](const Eyes::Inspection &found) {
            Gate::Step step;
            step.action = from.action;
            step.window = front;
            step.element = found.element;
            const Gate::Rules rules{"risky", parts.settings->privateApps()};
            // A place in something big, such as a page, has to look as it did too.
            const bool byPlace = from.action.element == 0;
            const bool there = (!byPlace || found.same)
                && (!from.element.isValid() || (found.element.role == from.element.role && found.element.name == from.element.name && (!byPlace || found.element.box == from.element.box)));
            if (!there || Gate::judge(step, rules).answer != Gate::Go) {
                finishSteps(menuClosed(), false);
                return;
            }
            doingIn = front;
            perform(from.action, byPlace ? from.place : found.element.box.center(), {}, within([this, action, front] { findAgain(action, front, 12); }));
        }));
    }
    // The same for a menu of the desktop, which goes when somebody clicks beside it: also
    // on the button that says yes. The shortcut that opened it does so once more, and the
    // line has to be there again as it was in the picture.
    bool opensAgain(const Action &action) {
        if (!isApproved() || call.reopened || !overlay.isEmpty() || seen.overlay.isEmpty() || opener.action.type != Action::Shortcut || !action.usesPointer() || !action.hasPosition)
            return false;
        const Opener from = std::exchange(opener, {});
        call.reopened = true;
        doingIn = {};
        perform(from.action, {}, {}, within([this, action] { menuAgain(action, 16); }));
        return true;
    }
    void menuAgain(const Action &action, int tries) {
        if (putsOff(within([this, action, tries] { menuAgain(action, tries); })))
            return;
        parts.hands->forgetPointer();
        const auto notYet = [this, action, tries] {
            if (tries > 1)
                QTimer::singleShot(80, this, within([this, action, tries] { menuAgain(action, tries - 1); }));
            else
                finishSteps(menuClosed(), false);
        };
        const auto menu = parts.hyprland->overlay();
        if (menu)
            setOverlay(*menu);
        if (!menu || overlay != seen.overlay) {
            notYet();
            return;
        }
        const QPoint point = action.position.toPoint();
        parts.eyes->inspect(seen, point, {}, {}, covering(point), within([this, action, notYet](const Eyes::Inspection &found) {
            if (!found.same)
                notYet();
            else if (const auto windows = windowsForStep())
                approach(action, *windows);
        }));
    }

    void findAgain(const Action &action, const Window &front, int tries) {
        if (putsOff(within([this, action, front, tries] { findAgain(action, front, tries); })))
            return;
        const auto notYet = [this, action, front, tries] {
            if (tries > 1)
                QTimer::singleShot(80, this, within([this, action, front, tries] { findAgain(action, front, tries - 1); }));
            else
                finishSteps(menuClosed(), false);
        };
        const auto there = windowsForStep();
        if (!there)
            return;
        const QList<Window> windows = *there;
        if (!windows.value(0).isSame(front)) {
            finishSteps(menuClosed(), false);
            return;
        }
        if (action.element == 0) {
            const QPoint point = action.position.toPoint();
            parts.eyes->inspect(seen, point, {}, windowAt(point, windows), covering(point),
                                within([this, action, windows, notYet](const Eyes::Inspection &found) {
                if (hasVanished(found))
                    notYet();
                else
                    approach(action, windows);
            }));
            return;
        }
        parts.eyes->names(front, within([this, action, windows, notYet](const QList<Element> &elements, bool complete) {
            QList<Element> same;
            for (const Element &element : elements)
                if (element.role == askedOn.role && (element.name == askedOn.name || (askedOn.name.endsWith(QChar(0x2026)) && element.name.startsWith(askedOn.name.chopped(1)))))
                    same << element;
            if (!complete || same.size() != 1) {
                notYet();
                return;
            }
            same.first().id = action.element;
            same.first().name = askedOn.name;
            approach(action, windows, same.first());
        }));
    }

    QPoint insisted{-1, -1};
    // The words that didn't come up while nothing moved.
    QStringList waitedFor;
    // Something was scrolled since the list was made, so what was in view then
    // may not be any more.
    bool scrolledSince = false;

    // What a web page has further up or down, or had in view a few steps ago.
    void bringToView(const Action &action) {
        const Element element = *seen.known(action.element);
        const auto windows = windowsForStep();
        if (!windows)
            return;
        const Window front = windows->value(0);
        if (!front.isSame(seen.window)) {
            finishSteps(QStringLiteral("another window is in front now."), false);
            return;
        }
        // Not in a window that is off limits, not even that.
        if (pointingAt(front).answer == Gate::Refuse) {
            Gate::Step there;
            there.window = front;
            there.action = action;
            judge(there, {});
            return;
        }
        scrolledSince = true;
        parts.eyes->bring(element, front, within([this, action](const Element &now) {
            // That is where it is from now on, for what gets typed in it.
            for (Element &listed : seen.beyond)
                if (now.isValid() && listed.id == action.element)
                    listed.box = now.box;
            if (now.isValid()) {
                if (const auto windows = windowsForStep())
                    approach(action, *windows, now);
            } else
                finishSteps(QStringLiteral("it couldn't be brought into view, or something lies over it there. Scroll to it, and look again."), false);
        }));
    }

    // The strictest of what there is to say about it. A drag also touches the
    // window it ends in, and one that ends on the same button is a click.
    // The least there is to do with a window: whether Omargo may at all.
    Gate::Verdict pointingAt(const Window &window) const {
        Gate::Step step;
        step.window = window;
        step.action.type = Action::Hover;
        return window.isValid() ? verdictOn(step, window) : Gate::Verdict();
    }

    // The user's own words of this request ask to sign in, and here is where: in the
    // window they were in, for as long as Omargo stayed there, or in what they named.
    // What the AI says, or a page, doesn't count.
    bool asksToSignIn(const Window &window) const {
        Instant::SignIn wish = Instant::SignIn::Unsaid;
        QStringList words;
        for (const Part &part : said) {
            const bool theirs = !part.overheard || Instant::isAddressed(part.text);
            const Instant::SignIn one = Instant::signIn(withoutAsking(part.text));
            // A no counts whoever it was for: it only makes Omargo ask.
            if (one == Instant::SignIn::Denied || (one == Instant::SignIn::Asked && theirs))
                wish = one;
            if (theirs)
                words << part.text;
        }
        if (wish != Instant::SignIn::Asked)
            return false;
        const QString last = wentTo.value(wentTo.size() - 1), all = words.join('\n');
        if (last.isEmpty() && window.isSame(askedFrom))
            return Gate::isAt(Instant::signInPlace(all), window) && Gate::isStillThere(askedFrom, window);
        return Gate::isNamed(all, Apps::isAddress(last) ? last : Gate::nameOf(window));
    }

    // Whoever asks for a recording of the screen has said yes to it. With the microphone
    // only when they spoke of that as well.
    bool asksToRecord(const QString &own) const {
        Instant::Recording wish;
        for (const Part &part : said) {
            const Instant::Recording one = Instant::recording(withoutAsking(part.text));
            const bool theirs = !part.overheard || Instant::isAddressed(part.text);
            if (one.denied)
                wish.asked = false;
            else if (one.asked && theirs)
                wish.asked = true;
            // The last they said about it counts.
            wish.microphone = !one.silent && (wish.microphone || (one.microphone && theirs));
        }
        return wish.asked && (wish.microphone || !own.contains("microphone"));
    }

    // The same for one window, which is what they had in front of them or what they named.
    // Whoever says it to an open microphone has to have said it to Omargo.
    bool asksToClose(const Window &window) const {
        Instant::Closing wish;
        Window front;
        for (qsizetype i = qMin(closedFor, said.size()); i < said.size(); ++i) {
            const Instant::Closing one = Instant::closing(withoutAsking(said[i].text));
            if (one.denied || (one.asked && mayPress(said[i]))) {
                wish = one;
                front = said[i].front;
            }
        }
        bool named = false;
        return wish.asked && Gate::isMeant(wish.called, window, &named) && (named || window.isSame(front));
    }
    // "Close the drawing and don't save it": then that is answered before the app asks. Once
    // for each time they say it, for the next one may be about something else.
    bool saidNotToSave() const {
        Instant::Saving wish = Instant::Saving::Unsaid;
        for (qsizetype i = qMin(leftFor, said.size()); i < said.size(); ++i)
            if (const Instant::Saving one = Instant::savingIn(said[i].text); one == Instant::Saving::Save || (one == Instant::Saving::Leave && mayPress(said[i])))
                wish = one;
        return wish == Instant::Saving::Leave;
    }
    qsizetype leftFor = 0;
    // They asked for one window to be closed, and that is done: another one is the AI's own
    // idea, which may have heard it wrong. Then they are asked, whatever they have set.
    bool closesAnother(const Window &window) const {
        if (closedFor == 0 || closedFor < said.size() || asksToClose(window))
            return false;
        static const QRegularExpression::PatternOptions loose = QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption;
        static const QRegularExpression closes("\\b(clos(e|ing)|quit|exit|shut|tidy|clean|sluit(en)?|afsluiten|dicht|ruim|opruimen|weg)\\b", loose),
            more("\\b(all|both|everything|them|those|these|windows|rest|others?|apps|programs|alles|alle|allebei|beide|ze|deze|vensters|programma's|andere)\\b", loose),
            between("[,;:.!?]+(?=\\s|$)|\\b(and|en)\\b", loose);
        for (const Part &part : said) {
            if (!closes.match(part.text).hasMatch())
                continue;
            if (more.match(part.text).hasMatch())
                return false;
            // "Close the browser and the spreadsheet."
            for (const QString &piece : QString(part.text).split(between, Qt::SkipEmptyParts))
                if (bool named = false; Gate::isMeant(QString(piece).remove(closes), window, &named) && named)
                    return false;
        }
        return true;
    }
    // The first of some steps that together close every window there is, but for those that
    // it may not close: its own, and those of an app they keep private.
    bool takesAllWindows(Gate::Step step, const Gate::Rules &rules) const {
        QSet<QString> going;
        for (qsizetype i = 0; i < call.steps.size(); ++i)
            if (const Action &one = call.steps[i]; one.type == Action::CloseWindow) {
                if (i < call.next)
                    return false;
                going << (one.window.isEmpty() ? inFront().address : one.window);
            }
        qsizetype closes = 0;
        for (const Window &window : seen.windows) {
            step.window = window;
            if (going.contains(window.address))
                ++closes;
            else if (Gate::judge(step, rules).answer != Gate::Refuse)
                return false;
        }
        return closes > 1;
    }
    // How much of what was said has had its window closed: it was about one.
    qsizetype closedFor = 0;

    // Most steps go ahead at once. Only for a question does it matter what the launcher
    // calls the app, and whether the user had asked for this very thing.
    Gate::Verdict judged(Gate::Step step, const Gate::Rules &rules) const {
        step.hasMore = step.window.pid > 0 && std::any_of(seen.windows.begin(), seen.windows.end(), [&](const Window &other) { return other.pid == step.window.pid && other.address != step.window.address; });
        const Gate::Verdict verdict = Gate::judge(step, rules);
        if (verdict.answer == Gate::Go)
            return verdict;
        for (const App &app : parts.apps->all())
            if (app.windowClass.compare(step.window.itsApp(), Qt::CaseInsensitive) == 0)
                step.window.appName = app.name;
        step.signsIn = verdict.kind == "signin" && asksToSignIn(step.window);
        step.recordsAsAsked = asksToRecord(step.action.own);
        // Who wants to be asked about every step is asked about this one, by its name.
        step.closesAsAsked = verdict.kind == "close" && rules.confirm != "always" && asksToClose(step.window);
        step.besidePassword = step.window.isSame(seen.window) && std::any_of(seen.elements.begin(), seen.elements.end(), [](const Element &element) { return element.password; });
        return Gate::judge(step, rules);
    }

    Gate::Verdict verdictOn(const Gate::Step &step, const Window &end) const {
        const Gate::Rules rules{parts.settings->confirm(), parts.settings->privateApps(), cookies.isEmpty() ? parts.settings->cookies() : cookies,
                                // Nobody waits for what it does while it looks over its work, so that closes nothing.
                                lookingOver == Mending || parts.settings->asksToClose() || closesAnother(step.window)};
        Gate::Verdict verdict = judged(step, rules);
        // Also when the first is a terminal, which is asked about anyway: a yes to that one
        // would be all there is, and the others went without a question.
        const bool single = verdict.answer == Gate::Go || (verdict.kind == "close" && !rules.asksToClose && rules.confirm != "always");
        if (single && step.action.type == Action::CloseWindow && takesAllWindows(step, rules))
            return Gate::closesAll();
        if (step.action.type != Action::Drag)
            return verdict;
        const auto also = [&](const Gate::Step &other) {
            const Gate::Verdict more = judged(other, rules);
            if (more.answer > verdict.answer)
                verdict = more;
        };
        if (!end.isSame(step.window)) {
            Gate::Step drop = step;
            drop.window = end;
            also(drop);
        }
        const QPoint to = step.action.end.toPoint();
        if (step.element.isValid() ? step.element.box.contains(to) : (to - step.action.position.toPoint()).manhattanLength() <= 80) {
            Gate::Step click = step;
            click.action.type = Action::Click;
            also(click);
        }
        return verdict;
    }

    // Refusals are also for the model, but not which app the user keeps private,
    // and in a terminal it hears how to get going again.
    QString forTheModel(const Gate::Verdict &verdict, const Gate::Step &step) const {
        if (verdict.kind == "private")
            return QStringLiteral("Omargo refused it: that is an app the user keeps private.");
        QString told = "Omargo refused it: " + verdict.title + ' ' + verdict.detail;
        if (Gate::isTerminal(step.window) && step.typed.contains(QChar(CommandLine::unknown)))
            told += QStringLiteral(" There may be something on the line already. Press Ctrl+C first, which leaves an empty line whatever is on it, and type the command again.");
        return told;
    }

    void judge(const Gate::Step &given, std::optional<QPoint> place, const Window &end = {}) {
        // It was only being looked at, so nothing of it was done.
        if (call.corrected) {
            --q->m_stepCount;
            finishSteps(hadSomethingToSay, false);
            return;
        }
        // The strip went while this place was being looked at.
        if (place && stirred.contains(*place)) {
            finishSteps(QStringLiteral("the windows there changed since the picture was taken."), false);
            return;
        }
        Gate::Step step = given;
        Gate::Verdict verdict = verdictOn(step, end);
        // Then it is a click on something without a name in the app in front, unless
        // what lies under the menu asks for more care.
        if (maybeInMenu && step.action.usesPointer()) {
            Gate::Step menu = step;
            menu.window = seen.window;
            menu.element = {};
            if (const Gate::Verdict other = verdictOn(menu, end); other.answer >= verdict.answer) {
                step = menu;
                verdict = other;
            }
        }
        const QString what = verdict.title + '\n' + verdict.detail;
        if (verdict.answer == Gate::Refuse) {
            // Not the detail: that may quote what was going to be typed.
            record("refused", verdict.title, step.window.itsApp(), Tools::inWords(step.action, seen));
            noteStep(QStringLiteral("refused step %1 in %2 (%3): ").arg(call.next + 1).arg(appOf(step.window), verdict.kind) + "%1 — %2" + aboutStep(step.action), {reason(verdict.title), inLog(step.action)});
            if (call.instant || call.compact)
                problem(verdict.detail.isEmpty() ? verdict.title : verdict.title + ' ' + verdict.detail, {}, verdict.title);
            else
                finishSteps(forTheModel(verdict, step), false);
            return;
        }
        // They may still say something else, and there is no taking this back.
        if (talk.on && (talk.doubts || verdict.answer == Gate::Ask || verdict.kind == "close" || verdict.kind == "signin")) {
            noteStep(QStringLiteral("keeps step %1 until they are done talking (%2): ").arg(call.next + 1).arg(verdict.kind) + "%1", {inLog(step.action)});
            --q->m_stepCount;
            talk.holds = go;
            slow.stop();
            setStep(tr("Waiting until you have said it all"));
            return;
        }
        // Nobody asked for this step, so nobody has to say yes to it either.
        if (verdict.answer == Gate::Ask && lookingOver == Mending) {
            noteStep(QStringLiteral("doesn't do step %1 while it looks over its work (%2): ").arg(call.next + 1).arg(verdict.kind) + "%1", {inLog(step.action)});
            finishSteps(QStringLiteral("not done: that takes a yes from the user, and they aren't waiting for this. Leave it, or put it right in another way."), false);
            return;
        }
        // "Discard changes" below "Save changes?" is the same as "Don't save" there.
        const bool leaves = verdict.answer == Gate::Ask && (Gate::losesWork(verdict) || (Gate::throwsAway(verdict) && asksToSave(step))) && parts.settings->confirm() != "always" && (call.named || saidNotToSave());
        if (leaves) {
            jot(DebugLog::Omargo, QStringLiteral("doesn't ask first in %1: you said not to save it").arg(appOf(step.window)));
            leftFor = said.size();
        }
        if (verdict.answer == Gate::Ask && !leaves && (approved != what || approvedStep != call.next || isOtherRow(step)) && !isSameRow(step, verdict)) {
            // Another question would only close the menu once more.
            if (call.reopened) {
                finishSteps(menuClosed(), false);
                return;
            }
            askedRow = step.overlay.isEmpty() ? QString() : rowOf(step);
            askedIn = step.window.itsApp();
            askedOn = step.action.usesPointer() && !maybeInMenu ? step.element : Element();
            if (maybeInMenu)
                askedOn.role = "menu item";
            askedFor = Tools::inWords(step.action, seen);
            askedNames = namesOf(step);
            appAsksToSave = asksToSave(step);
            askedWindow = step.window;
            jot(DebugLog::Omargo, QStringLiteral("asks you first, before step %1 in %2 (%3): ").arg(call.next + 1).arg(appOf(step.window), verdict.kind) + "%1 — %2" + aboutStep(step.action) + whyAsked(step),
                 {reason(verdict.title), inLog(step.action), step.focus.namedByValue ? QString() : Labels::shown(step.focus.name, 60)});
            askUser(verdict, !place || !monitorNow.contains(*place));
            return;
        }
        if (verdict.answer == Gate::Go && verdict.kind == "signin")
            jot(DebugLog::Omargo, QStringLiteral("doesn't ask first in %1: you asked to sign in there").arg(appOf(step.window)));
        if (verdict.answer == Gate::Go && verdict.kind == "close") {
            const bool theirs = asksToClose(step.window);
            // Without a question nobody sees which one goes, so it has to be the one in the picture.
            if (!theirs && step.action.type == Action::Shortcut && (newFront || !step.window.isSame(keyboard))) {
                finishSteps(QStringLiteral("another window is in front than in the picture. Look which one it is first."), false);
                return;
            }
            jot(DebugLog::Omargo, QStringLiteral("doesn't ask first in %1: %2").arg(appOf(step.window), theirs ? "you asked to close it" : "you don't want to be asked before a window closes"));
            if (theirs)
                closedFor = said.size();
        }
        approved.clear();
        nodded = verdict.answer == Gate::Ask;
        // The answer may have come in while the user opened the panel.
        if (q->m_wantsKeyboard || !voicePhase.isEmpty()) {
            --q->m_stepCount;
            held = true;
            return;
        }
        carryOut(step, place);
    }

    // Without the strip its windows are somewhere else, and a yes about something in one
    // of them would be for nothing.
    // What the button in a question is called, as far as the question itself stands by it:
    // the AI may call it something else than it is, and an app now and then as well.
    static QStringList namesOf(const Gate::Step &step) {
        // Of a drag it is what is dragged, and says nothing of whether it may.
        if (!step.action.usesPointer() || step.action.type == Action::Drag)
            return {};
        QStringList names;
        if (const QString name = step.element.name; !name.isEmpty() && (step.at.isEmpty() || Labels::isWithin(name, step.at)))
            names << name;
        if (step.close && !step.clear.isEmpty())
            names << step.clear;
        // Without either there is only what the AI makes of it, and the question says so.
        if (names.isEmpty() && step.element.name.isEmpty() && step.at.isEmpty())
            names << step.action.target;
        return names;
    }

    void askUser(const Gate::Verdict &question, bool mayMove = true) {
        asked = question;
        throwsAway = Gate::throwsAway(question);
        // Whoever reads the button aloud means it. "Discard changes" can be that too.
        const bool unsaved = Gate::losesWork(question) || (throwsAway && appAsksToSave);
        // The app asks "Save changes?" there, so what its button says is clearer than a yes.
        askedLeave = {};
        for (const QString &name : std::as_const(askedNames))
            if (unsaved && askedLeave.isEmpty() && Labels::topic(name, Labels::Button) == Labels::Discard)
                askedLeave = Labels::shown(name, 30);
        saidYesAt = 0;
        // With an "OK" or a "Leave" the app asks the same as Omargo does, unless it asks whether
        // to save. With a key it isn't known.
        yesIsClear = unsaved && askedLeave.isEmpty() && !appAsksToSave && (Labels::isYes(askedNames.value(0)) || Labels::isLeaving(askedNames.value(0)));
        if (unsaved && askedLeave.isEmpty())
            askedLeave = Gate::yesTo(question);
        const QString yes = unsaved ? askedLeave : Gate::yesTo(question);
        if (!yes.isEmpty())
            askedNames << yes;
        // Without the words of an answer: said aloud, those would be taken for its own voice.
        const QString title = asksWhich() ? tr("What about the unsaved changes?") : question.title;
        QVariantMap all{{"title", title}, {"detail", question.detail}, {"kind", question.kind}, {"yes", yes}, {"seconds", parts.answerWithin}};
        // Beside "Don't save" a "No" could be either.
        if (unsaved)
            all["no"] = tr("Cancel");
        set(&Assistant::m_confirmation, all, &Assistant::confirmationChanged);
        slow.stop();
        countdown.start();
        askedAt = Voice::now();
        waitsUntil = 0;
        if (q->m_listening)
            noteOnQuestion(howToAnswer(question));
        if (mayMove)
            comeAlong();
        if (!q->m_wantsKeyboard && !strip)
            showOn(monitorAsked);
        // Who hears a question answers it aloud, unless they hear that this isn't one for that.
        sayAloud(q->m_listening && !question.canBeSaid() ? title + ' ' + tr("This one takes a click or a key.") : title);
        setState("confirming");
        // Whatever the user is typing elsewhere goes here now, where Enter
        // means no.
        setKeyboard(true);
    }

    void carryOut(const Gate::Step &step, std::optional<QPoint> place) {
        const Action &action = step.action;
        const auto finished = within([this, step] { stepDone(step); });
        QString error;
        switch (action.type) {
        case Action::Wait:
            if (action.words.isEmpty() && action.gone.isEmpty())
                waitBlind(step);
            else
                waitFor(step);
            return;
        case Action::Enter:
            enterField(step);
            return;
        case Action::Choose:
            choose(step);
            return;
        case Action::Verify:
            readBack(step, 6);
            return;
        case Action::Open: {
            const QList<Monitor> monitors = parts.hyprland->monitors();
            const QList<Window> before = parts.hyprland->windows(monitors);
            if (!open(action.text, &error)) {
                // It may begin with the name of the app, and is for the user as well.
                finishSteps(error.left(1).toUpper() + error.mid(1), false);
                return;
            }
            parts.hands->forgetPointer();
            if (call.instant)
                finished();
            else
                afterWindowOpens(!Apps::isPlace(action.text), within([this, step, before, monitors] {
                    call.came = whatCame(before, monitors, Apps::isPlace(step.action.text));
                    stepDone(step);
                }));
            return;
        }
        case Action::Focus:
        case Action::MoveWindow:
        case Action::CloseWindow: {
            const QString command = action.type == Action::MoveWindow ? Hyprland::moveWindow(action.window, action.text)
                : action.type == Action::Focus ? Hyprland::focus(action.window)
                                               : QString("hl.dsp.window.close({ window = %1 })").arg(Hyprland::quoted("address:" + action.window));
            if (!parts.hyprland->dispatch(command, &error)) {
                finishSteps(error, false);
                return;
            }
            // Hyprland puts the pointer in the window it goes to.
            parts.hands->forgetPointer();
            QTimer::singleShot(40, this, finished);
            return;
        }
        default:
            break;
        }

        Action exact = action;
        if (action.type == Action::Type_ && losesEmoji(step.window)) {
            exact.text = withoutEmoji(action.text);
            if (exact.text != action.text)
                call.aside = QStringLiteral("This app can't get emoji typed, so they were left out.");
            if (exact.text.trimmed().isEmpty() && exact.text != action.text) {
                finishSteps(QStringLiteral("this app can't get emoji typed."), false);
                return;
            }
        }
        std::optional<QPoint> where = place;
        // Scrolling goes to whatever is under the pointer.
        if (action.type == Action::Scroll && !where && step.window.isValid()) {
            const auto there = windowsForStep();
            if (!there)
                return;
            const QList<Window> windows = *there;
            const auto pointer = parts.hyprland->cursor();
            if (!pointer || !windowAt(*pointer, windows).isSame(step.window) || panel.contains(*pointer))
                where = step.window.geometry.center();
            if (where && !windowAt(*where, windows).isSame(step.window)) {
                finishSteps(QStringLiteral("another window lies over it."), false);
                return;
            }
        }
        doingIn = step.window;
        pressedAt = where.value_or(QPoint());
        if (action.type == Action::Shortcut && !action.own.isEmpty()) {
            if (!parts.recorder) {
                finishSteps(QStringLiteral("Omargo can't do that here."), false);
                return;
            }
            parts.recorder->run(action.own, within([this, step](const Recorder::Outcome &outcome) {
                if (outcome.ok)
                    stepDone(step, ". " + recorded(step.action.own, outcome));
                else
                    finishSteps(outcome.error, false);
            }));
            return;
        }
        if (action.type == Action::Shortcut) {
            const Binds::Bind *bind = parts.binds ? parts.binds->find(action.text) : nullptr;
            // What it sets off may show before the keys are up again.
            news.invalidate();
            perform(exact, where, action.end, within([this, finished, most = bind && bind->starts ? 1500 : 150] {
                parts.hands->forgetPointer();
                if (news.isValid())
                    QTimer::singleShot(qMax<qint64>(0, 180 - news.elapsed()), this, finished);
                else
                    afterWindowOpens(false, finished, most, most < 4000);
            }));
            return;
        }
        perform(exact, where, action.end, finished);
    }
    // Since a window, a menu or a workspace last came into view.
    QElapsedTimer news;
    static bool isNews(const QString &event) { return event == "openwindow" || event == "openlayer" || event == "activewindowv2" || event == "workspacev2"; }

    // Has the hands do it, with the panel out of the way when it is over the spot.
    void perform(const Action &action, std::optional<QPoint> place, const QPointF &end, std::function<void()> done) {
        Hands::Step step;
        step.action = action;
        step.hasPosition = place.has_value();
        step.position = place.value_or(QPoint());
        step.end = end;
        // As they are now: the pointer's position goes out as a part of the whole.
        step.layout = Hyprland::layout(parts.hyprland->monitors());
        if (action.type == Action::Type_ || action.type == Action::Key)
            step.window = doingIn.address;
        step.speed = parts.settings->speed();
        QRegion near;
        for (const QRect &part : panel)
            near += part.adjusted(-8, -8, 8, 8);
        const bool under = place && (near.contains(*place) || (action.type == Action::Drag && near.contains(end.toPoint())));
        const auto go = within([this, step, done] {
            if (!parts.takeover->works()) {
                standStill(nothingStopsIt());
                return;
            }
            doing = step.action.type;
            pointing = step.action.usesPointer();
            connect(parts.hands, &Hands::finished, this, [this, done, task = this->task, go = this->go, doing = this->doing, doingIn = this->doingIn](Hands::Outcome outcome, const QString &error) {
                // How much of it was typed nobody knows.
                if (outcome != Hands::Done && (doing == Action::Type_ || doing == Action::Key))
                    lineChanged(doingIn);
                set(&Assistant::m_clickThrough, false, &Assistant::clickThroughChanged);
                if (task != this->task || go != this->go || !running)
                    return;
                if (outcome == Hands::Done)
                    done();
                else if (outcome == Hands::Failed)
                    finishSteps(error, false);
                else if (outcome == Hands::Unsure)
                    standStill(error);
                else
                    pause();
            }, Qt::SingleShotConnection);
            call.began = call.began || step.action.type != Action::Hover;
            if (!parts.hands->perform(step))
                finishSteps(QStringLiteral("the mouse and keyboard were still busy."), false);
        });
        if (under && !q->m_clickThrough) {
            set(&Assistant::m_clickThrough, true, &Assistant::clickThroughChanged);
            QTimer::singleShot(35, this, go);
        } else {
            go();
        }
    }

    bool open(const QString &target, QString *error) {
        if (Apps::isPlace(target))
            return parts.apps->open(target, error);
        const App app = parts.apps->find(target);
        if (app.isValid())
            return parts.apps->launch(app, error);
        *error = tr("There is no app, file or folder called “%1”.").arg(target.left(60));
        return false;
    }

    // What opening something brought about. The picture shows one monitor, and
    // nothing of what came on another workspace.
    QString whatCame(const QList<Window> &before, const QList<Monitor> &were, bool isPlace) const {
        const QList<Monitor> monitors = parts.hyprland->monitors();
        const QList<Window> now = parts.hyprland->windows(monitors);
        const auto place = [](const QString &workspace, int id, const QList<Monitor> &all) {
            const auto on = std::find_if(all.begin(), all.end(), [id](const Monitor &monitor) { return monitor.id == id; });
            return "on workspace " + Tools::workspaceName(workspace, id, all) + (on != all.end() && all.size() > 1 ? " of monitor " + on->name : QString());
        };
        const auto told = [&](const Window &window) {
            const auto user = std::find_if(were.begin(), were.end(), [](const Monitor &monitor) { return monitor.focused; });
            QString text = Gate::isPrivate(window, parts.settings->privateApps()) ? QStringLiteral("a private app") : Tools::quoted(window.appClass, 80) + ' ' + Tools::quoted(window.title, 80);
            text += ", " + place(window.workspace, window.monitor, monitors);
            if (user != were.end() && user->workspace != window.workspace && user->specialWorkspace != window.workspace)
                text += ". That isn't where the user was, " + place(user->workspace, user->id, were);
            return text;
        };
        for (const Window &window : now)
            if (!byAddress(window.address, before).isSame(window))
                return "a new window came: " + told(window);
        const Window front = now.value(0);
        if (front.isValid() && !front.isSame(before.value(0)))
            return "no new window, but one that was open already came to the front: " + told(front);
        // A page or a file can open in a window that stays where it is, while the
        // title of another one counts on.
        for (const bool surely : {true, false})
            for (const Window &window : now)
                if (const QString title = byAddress(window.address, before).title; isPlace && window.title != title && !(surely && isSamePage(title, window.title, {})))
                    return "no new window, but this one shows something else now: " + told(window);
        return QStringLiteral("started, but no window came yet. It may need longer: wait and look, before you open it again");
    }

    // An app takes a moment to show its window, or never does. A page or a file
    // may also open in the window that is in front already, which says so.
    void afterWindowOpens(bool inOneOfItsOwn, std::function<void()> then, int most = 4000, bool any = false) {
        auto *wait = new QObject(this);
        const auto finish = [wait, then = std::move(then)] {
            wait->deleteLater();
            wait->disconnect();
            then();
        };
        auto *limit = new QTimer(wait);
        limit->setSingleShot(true);
        connect(limit, &QTimer::timeout, wait, finish);
        // The window in front reports each change of its title the same way.
        const QString front = inOneOfItsOwn ? parts.hyprland->front().mid(2) : QString();
        const QDeadlineTimer last(most);
        connect(parts.hyprland, &Hyprland::happened, wait, [limit, front, last, any](const QString &name, const QString &data) {
            // The window is there; its contents need a moment more.
            if (name == "openwindow" || (name == "activewindowv2" && data != front) || (any && isNews(name)))
                limit->start(int(qMin<qint64>(180, last.remainingTime())));
        });
        limit->start(most);
    }

    void stepDone(const Gate::Step &step, const QString &but = {}) {
        const Action &action = step.action;
        const bool own = action.byName && action.type == Action::Wait;
        // The model wrote one step, and the user sees one line for each field.
        if (own)
            jot(DebugLog::Omargo, QStringLiteral("goes on to the next of the plan"));
        else if (!action.filling || (action.type != Action::Key && action.type != Action::Type_ && action.type != Action::Choose && action.type != Action::Verify))
            record("step", Tools::inWords(action, seen), step.window.itsApp());
        if (!own && (!action.filling || action.type == Action::Verify))
            call.done << Tools::report(action) + ": " + (action.type == Action::Open && !call.came.isEmpty() ? call.came : QStringLiteral("done")) + but;
        noteStep(QStringLiteral("did step %1 of %2 in %3, in %4 ms: ").arg(call.next + 1).arg(call.steps.size()).arg(appOf(step.window)).arg(sinceStep.isValid() ? sinceStep.elapsed() : 0) + "%1" + aboutStep(action), {inLog(action)});
        if (action.type != Action::Wait && action.type != Action::Verify && action.type != Action::Enter) {
            didFor << forTheSmallModel(action);
            closedWithIt = false;
        }
        sinceStep.start();
        scrolledSince |= action.type == Action::Scroll || action.type == Action::Enter || action.type == Action::Key;
        ++call.next;
        noteDeed(step);
        noteMade(step);
        if (action.type == Action::Open)
            wentTo << action.text;
        else if (action.type == Action::Type_)
            // In an address bar, or in a field where it goes nowhere: asking once more is
            // all that costs.
            for (const QString &line : action.text.split('\n', Qt::SkipEmptyParts))
                if (const QUrl address = Apps::address(line.trimmed()); !address.isEmpty() && address.scheme() != "mailto")
                    wentTo << line.trimmed();
        if (action.type == Action::Open)
            opened << action.text;
        else if (action.type != Action::Wait)
            didMore = touched = true;
        rememberOpener(step);
        const bool inside = step.overlay.isEmpty() && step.window.isValid() && !isForTheDesktop(action)
            && (action.usesPointer() || action.filling || action.type == Action::Type_ || action.type == Action::Key);
        if (action.type != Action::Wait) {
            call.wide = call.wide || !inside || (call.in.isValid() && !call.in.isSame(step.window));
            call.in = step.window;
        }
        call.fading = 0;
        call.reopened = false;
        keepTrack(step);
        progress();
        // What the step sets off has to begin before the next one lands in it.
        const int pause = action.type == Action::Wait ? 0 : action.type == Action::Type_ || (action.filling && action.type != Action::Click) ? 15 : action.type == Action::Hover || action.type == Action::Scroll ? 60 : 90;
        QTimer::singleShot(call.next < call.steps.size() ? pause : 0, this, within([this] { nextStep(); }));
    }

    // Follows what has the keyboard and what is typed there, for the Gate.
    void keepTrack(const Gate::Step &step) {
        const Action &action = step.action;
        if (!step.overlay.isEmpty() && action.usesPointer() && action.type != Action::Hover && action.type != Action::Scroll) {
            // What is chosen there can bring up any window, or another menu, so
            // what comes next isn't for the window under it.
            typed.remove(step.overlay);
            keyboard = {};
            focus = {};
            newFront = true;
            doubt = std::max(doubt, Check);
        } else if (!step.overlay.isEmpty()) {
            typed[step.overlay] = Gate::typedAfter(typed.value(step.overlay), action);
        } else if (action.type == Action::Shortcut) {
            // Another window may be in front now. If it is one that was there
            // before, the AI looks first.
            newFront = true;
            doubt = std::max(doubt, Check);
        } else if (action.type == Action::Type_ || action.type == Action::Key) {
            const Gate::Where where = placeOf(step.window, action);
            typed[step.window.address] = Gate::typedAfter(typedAt(step.window), action, where);
            // Whatever was on the line, Enter and Ctrl+C leave nothing of it.
            if (where != Gate::Anywhere && Gate::typedAfter(QString(QChar(CommandLine::unknown)), action, where).isEmpty())
                emptied.insert(step.window.address);
            if (nodded)
                agreed = typedAt(step.window);
            lookedAround = false;
            if (!Gate::isTerminal(step.window))
                doubt = std::max(doubt, movesFocus(action));
        } else if (action.usesPointer() && action.type != Action::Hover && action.type != Action::Scroll) {
            keyboard = step.window;
            focus = sheetAround(step.element);
            seenAtFocus = step.seen;
            lookedAround = false;
            // Only a field is sure to take the keyboard itself.
            doubt = step.element.editable || Gate::isTerminal(step.window) ? Sure : Check;
            clicked.start();
            newFront = maybeInMenu;
            // A click in a terminal doesn't take away what is on its line, and
            // with the middle button it puts more there.
            typed[step.window.address] = Gate::isTerminal(step.window) ? Gate::typedAfter(typedAt(step.window), action) : QString();
        } else if (action.type == Action::Focus || action.type == Action::Open || action.type == Action::CloseWindow || action.type == Action::MoveWindow) {
            // Which window that is shows once it is there.
            keyboard = byAddress(action.type == Action::Focus || action.type == Action::MoveWindow ? action.window : QString(), seen.windows);
            newFront = !keyboard.isValid();
            focus = {};
            seenAtFocus.clear();
            doubt = std::max(doubt, Check);
        }
    }

    // A click on a cell gives the keyboard to the sheet it is in.
    Element sheetAround(const Element &element) const {
        for (const Element &one : element.role == "cell" ? seen.elements : QList<Element>())
            if (one.isSheet() && one.bus == element.bus && one.box.contains(element.box))
                return one;
        return element;
    }

    // What an action does to where the keyboard is, as far as anybody can tell.
    Doubt movesFocus(const Action &action) const {
        if (action.type == Action::Type_)
            return action.text.contains('\n') && !hasLines(focus) ? Lost : focus.isValid() && !focus.editable ? Check : Sure;
        const QString key = action.keys.last();
        const QStringList with = action.keys.mid(0, action.keys.size() - 1);
        if (with.isEmpty() || with == QStringList{"shift"}) {
            if ((key == "Return" || key == "KP_Enter") && hasLines(focus))
                return Sure;
            if (focus.isSheet() && (key == "Tab" || key == "ISO_Left_Tab"))
                return Sure;
            if (QStringList{"Tab", "ISO_Left_Tab", "Return", "KP_Enter", "Escape"}.contains(key))
                return Lost;
            // In a field, letters and arrows stay in the field.
            return focus.isValid() && focus.editable && !key.startsWith('F') ? Sure : Check;
        }
        return Check;
    }
    Gate::Where placeOf(const Window &window, const Action &action) const {
        if (!Gate::isTerminal(window))
            return Gate::Anywhere;
        // Going through all processes is only worth it where it matters.
        const bool matters = action.type == Action::Key && typedAt(window).contains(QChar(CommandLine::recalled));
        return matters && emptied.contains(window.address) && parts.atBashPrompt(window.pid) ? Gate::Bash : Gate::Terminal;
    }
    // Terminals with a line that Omargo saw become empty in this task.
    QSet<QString> emptied;

    // Somebody or something was at the line of this terminal.
    void lineChanged(const Window &window) {
        if (Gate::isTerminal(window))
            lineChanged(window.address);
    }
    void lineChanged(const QString &address) {
        emptied.remove(address);
        Action change;
        change.type = Action::Key;
        change.keys = QStringList{"Up"};
        typed[address] = Gate::typedAfter(typed.value(overlay.isEmpty() ? address : overlay), change);
    }
    // Nobody can tell which windows there are, so it can have been any of them.
    void anyLineChanged() {
        const QStringList before = typed.keys();
        for (const Window &window : std::as_const(seen.windows))
            lineChanged(window);
        // Also one that wasn't there yet at the last look.
        for (const QString &address : before)
            if (address.startsWith("0x") && !byAddress(address, seen.windows).isValid())
                lineChanged(address);
    }
    QString typedAt(const Window &window) const { return typed.value(overlay.isEmpty() ? window.address : overlay); }

    // Ends the call, all done or stopped at the step where it went wrong.
    void finishSteps(const QString &wrong, bool ok) {
        const Call finished = call;
        if (!ok)
            noteStep(QStringLiteral("didn't do step %1 of %2: ").arg(finished.next + 1).arg(finished.steps.size()) + (finished.next < finished.steps.size() ? "%1" + aboutStep(finished.steps[finished.next]) + ". " : QString("%1")) + "%2",
                     {finished.next < finished.steps.size() ? inLog(finished.steps[finished.next]) : QString(), reason(wrong)});
        moveOn();
        call.open = false;
        held = cutShort = false;
        approved.clear();
        if (finished.whole && ok) {
            did(finished.say);
            return;
        }
        if (finished.compact) {
            finishCompact(ok ? finished.say : QStringLiteral("Not done."));
            if (ok)
                did(finished.say, true);
            else
                problem(forTheUser(wrong), finished.began ? "" : "retry");
            return;
        }
        // Without an AI there is nobody to tell.
        if (finished.whole && !connected) {
            problem(forTheUser(wrong), finished.began ? "" : "retry");
            return;
        }
        if (finished.ahead) {
            call = {};
            // Only what can't be about what has just opened: that may have a voice, a model or
            // a log of its own. With more said since, all of it is for the AI.
            static const QStringList only{"listening", "presentation", "fast_mode"};
            const bool isAll = ok && !finished.corrected && heardSoFar() == finished.heard;
            if (const Instant::Command more = isAll ? known(finished.rest, parts.hyprland->windows()) : Instant::Command(); (more.own == "setting" && only.contains(more.setting)) || more.own == "lock") {
                jot(DebugLog::Omargo, QStringLiteral("knows the rest without the AI as well: %1").arg(more.setting.isEmpty() ? more.own : more.setting));
                instantly(more);
                return;
            }
            restOfIt = isAll ? finished.rest : QString();
            sendRequest((finished.told.isEmpty() ? QString() : finished.told + '\n')
                            + (ok ? QStringLiteral("(Omargo has already done this part itself: %1.%2 The picture is from after that.)")
                                        .arg(finished.say, finished.came.isEmpty() ? QString() : " Of that: " + finished.came + '.')
                                  : QStringLiteral("(%1: not done, because %2)").arg(finished.say, wrong)), true);
            return;
        }
        if (finished.instant) {
            if (!ok) {
                problem(forTheUser(wrong), finished.began ? "" : "retry");
                return;
            }
            did(finished.say);
            return;
        }
        QStringList told;
        for (qsizetype i = 0; i < finished.done.size(); ++i)
            told << QString::number(i + 1) + ". " + finished.done[i];
        if (!ok && finished.next < finished.steps.size()) {
            const Action &failed = finished.steps[finished.next];
            const bool halfway = failed.filling && failed.type != Action::Verify;
            const QString where = !halfway ? QString() : failed.target.isEmpty() ? QStringLiteral("one of the fields: ") : Tools::quoted(failed.target, 60) + ": ";
            told << QStringLiteral("%1. %2: %3 %4%5").arg(finished.done.size() + 1).arg(Tools::report(failed), failed.type == Action::Verify ? "not all right:" : "not done, because", where, wrong);
            if (halfway)
                told << QStringLiteral("The fields after that one weren't filled in.");
            const auto rest = std::find_if(finished.steps.begin() + finished.next, finished.steps.end(), [halfway](const Action &step) { return !halfway || step.type == Action::Verify; });
            if (rest != finished.steps.end() && rest + 1 != finished.steps.end())
                told << QStringLiteral("The steps after it weren't done either.");
        }
        if (!finished.say.isEmpty())
            told << "The rest of the call wasn't understood. " + finished.say;
        if (!finished.aside.isEmpty())
            told << finished.aside;
        const bool all = ok && finished.say.isEmpty();
        // Looking around or waiting makes nothing good that didn't go before.
        const bool didSomething = std::any_of(finished.steps.begin(), finished.steps.end(), [](const Action &step) { return step.type != Action::Wait && step.type != Action::Hover && step.type != Action::Scroll && step.type != Action::Verify; });
        partWent(all && (didSomething || wentWell));
        setState("thinking");
        // A dialog that came up can be outside the part it is looking over.
        Eyes::Request request = lookingOver == Mending && inFront().isSame(madeIn) ? lookingAtIt(true) : looking(!finished.done.isEmpty());
        // A clock or a video next to it says nothing about these steps.
        const bool inside = finished.in.isValid() && !finished.wide;
        if (inside)
            request.within = finished.in.geometry;
        request.moved = finished.changed;
        const bool waits = std::all_of(finished.steps.begin(), finished.steps.end(), [](const Action &step) { return step.type == Action::Wait; });
        look(request, [this, id = finished.id, told, all, inside, in = finished.in, waits, tried = gist(finished.steps), typed = typedPiece(finished.steps), changed = finished.changed, over = finished.over](const Observation &observation, const QString &error) {
            QStringList lines = told;
            bool same = true;
            if (observation.isValid()) {
                // Then what is in front now has nothing to do with it, and may even be on another
                // monitor. Without knowing this nobody sees in that picture that it went well.
                if (inside && !observation.windows.isEmpty() && !byAddress(in.address, observation.windows).isValid()) {
                    const QString gone = QStringLiteral("the window that was in has closed");
                    lines << gone.left(1).toUpper() + gone.mid(1) + '.';
                    if (!didFor.isEmpty() && !std::exchange(closedWithIt, true))
                        didFor.last() += ", and " + gone;
                }
                same = !changed && !observation.changed && isAsBefore(seen, observation);
                const int times = waits ? 1 : circles.add(pointIn(seen), tried), round = waits ? 0 : circles.round();
                saw(observation);
                insisted = all ? QPoint(-1, -1) : insisted;
                if (same)
                    lines << QStringLiteral("Nothing seems to have changed %1, except maybe right at the pointer. If something should have, this may not have worked.")
                                 .arg(inside ? "in that window" : "on the screen");
                // Waiting for something is no circle.
                if (!same) {
                    gotSomewhere();
                } else if (!waits && !triedInVain.contains(tried)) {
                    triedInVain << tried;
                } else if (!waits) {
                    ++inVain;
                    if (isStuck())
                        return;
                    lines << QStringLiteral("You did exactly this before, and nothing changed then either. Do something else, or tell the user what is in the way.");
                }
                if (!same && times >= (isRoomy() ? mostRounds : mostCircles)) {
                    stuck();
                    return;
                }
                if (!same && times > 1)
                    lines << QStringLiteral("You are going round in circles: you were at exactly this point before, did exactly this, and ended up there again. %1 something else this time, or tell the user what is in the way.")
                                 .arg(isRoomy() ? "Unless that is what the user asked for, do" : "Do");
                else if (!same && round > 0)
                    lines << QStringLiteral("You have now done the same %1 steps three times in a row. Go on with that only if each round gets you further. Otherwise do something else, or tell the user what is in the way.").arg(round);
            } else {
                lines << "There is no new picture: " + error;
            }
            const bool known = over == heardSoFar() && !observation.changed;
            // Where nothing changed, what wasn't right still isn't.
            if (same && observation.isValid() && !waits && !isRoomy() && isDoubtful()) {
                if (wrongBefore(typed) >= mostWrongly) {
                    stuck();
                    return;
                }
                lines << QStringLiteral("What wasn't right still isn't: %1 ").arg(whatIsDoubtful()) + howItLands();
            }
            if (!same && !isRoomy() && !(all && known)) {
                answerWithDoubts(id, lines, all, all, typed);
                return;
            }
            if (!same)
                notRight = {};
            answer(id, lines.join('\n'), all, observation.isValid());
            if (all && !same)
                seeIfDone(known);
        });
    }

    // What a picture can miss: a tick under the pointer, or a window elsewhere.
    static bool isAsBefore(const Observation &before, const Observation &now) {
        const auto sameWindow = [](const Window &a, const Window &b) {
            return a.isSame(b) && a.title == b.title && a.geometry == b.geometry && a.onScreen == b.onScreen && a.workspace == b.workspace;
        };
        const auto sameElement = [](const Element &a, const Element &b) {
            return a.role == b.role && a.name == b.name && a.value == b.value && a.checked == b.checked && a.enabled == b.enabled && a.focused == b.focused;
        };
        return before.overlay == now.overlay && std::equal(before.windows.begin(), before.windows.end(), now.windows.begin(), now.windows.end(), sameWindow)
            && std::equal(before.elements.begin(), before.elements.end(), now.elements.begin(), now.elements.end(), sameElement);
    }

    // — Looking out for something —

    // Gate lets every wait through, since that touches nothing. This one reads.
    bool mayLookAt(const Window &window) const {
        return window.isValid() && !parts.hyprland->locked() && pointingAt(window).answer != Gate::Refuse && (parts.settings->view() != "window" || window.focused);
    }

    // Goes on the moment one of the words comes up, or the last of them is gone.
    void waitFor(const Gate::Step &step) {
        const Action &action = step.action;
        const bool presses = call.next + 1 < call.steps.size() && call.steps[call.next + 1].awaited;
        // Without them, what was there already would seem to have come up just now.
        const auto windows = windowsForStep();
        if (!windows)
            return;
        const Window front = windows->value(0);
        const bool sawIt = front.isSame(seen.window) && mayLookAt(front);
        Lookout::Order order;
        order.gone = action.gone;
        order.button = presses ? action.words.first() : QString();
        // The first is what is hoped for, and the others can be what goes wrong.
        order.inPart = action.words.mid(1);
        order.most = action.amount;
        // What comes at all comes soon, or something moves until then. The second time in a
        // row it asks for the same, it has looked and knows better.
        order.still = action.gone.isEmpty() && action.words != waitedFor ? parts.nothingMoves : 0;
        waitedFor = action.words;
        order.ready = [this] { return !parts.hyprland->locked(); };
        for (const QString &word : action.words) {
            // One that is there already says nothing by being there.
            if (!sawIt || Lookout::among({word}, order.button, front.title, seen.elements, nullptr, order.inPart).isEmpty())
                order.words << word;
            else if (action.byName)
                break;
            else if (order.words.isEmpty() && word == action.words.first()) {
                call.steps[call.next].target = word;
                // With nothing after it that counts on it, there is no harm in that.
                if (call.next + 1 == call.steps.size() && action.gone.isEmpty())
                    stepDone(step, ", but it was there before this call as well, so it says nothing about what the steps before it did");
                else
                    finishSteps(QStringLiteral("that is there already. Wait for words that aren't there yet."), false);
                return;
            }
        }
        call.only = call.before = false;
        if (action.byName && order.words.isEmpty()) {
            stepDone(step);
            return;
        }
        // What came up may be called something else than the AI thought, or be in a window
        // that can't be read. The small model sees that, and then nobody waits for nothing.
        if (glances() && action.gone.isEmpty()) {
            QElapsedTimer since;
            since.start();
            QTimer::singleShot(1000, this, within([this, step, since, wait = ++waits] {
                if (wait == waits)
                    peek(step, wait, since, false);
            }));
        }
        const bool unsure = byAddress(front.address, seen.windows).isValid() && !(sawIt && seen.complete);
        // It says what it is waiting for, which is better than that it is slow.
        slow.stop();
        soon.start(order, within([this, step, unsure](const Lookout::Sight &sight) { cameInTime(step, sight, unsure); }));
    }
    // The small model says that it is there, and those words aren't.
    void cameOtherwise(const Gate::Step &step) {
        soon.stop();
        waitedFor.clear();
        if (step.action.byName) {
            stepDone(step);
            return;
        }
        if (call.next + 1 == call.steps.size()) {
            stepDone(step, ", or something else came up that looks finished: those words weren't read");
            return;
        }
        finishSteps(QStringLiteral("those words didn't come up, but the window seems to be done. Look what is there."), false);
    }
    void cameInTime(const Gate::Step &step, const Lookout::Sight &sight, bool unsure) {
        ++waits;
        const Action &action = step.action;
        if (sight.what != Lookout::Sight::Word && sight.what != Lookout::Sight::Gone) {
            const int seconds = action.amount / 1000;
            // By another name it may be there all the same.
            if (action.byName && !sight.blind) {
                waitedFor.clear();
                stepDone(step);
                return;
            }
            if (sight.what == Lookout::Sight::Still) {
                finishSteps(QStringLiteral("that didn't come up, and nothing in the window has changed since. Look what is there instead. If it is still busy, wait for the same words once more: then Omargo waits the whole time."), false);
                return;
            }
            waitedFor.clear();
            finishSteps(sight.blind             ? QStringLiteral("Omargo can't read what is in this window. Use wait with amount alone, and look.")
                            : action.gone.isEmpty() ? QStringLiteral("that didn't come up in %1 seconds.").arg(seconds)
                                                    : QStringLiteral("that didn't go away in %1 seconds.").arg(seconds), false);
            return;
        }
        waitedFor.clear();
        call.only = sight.only;
        call.before = unsure && sight.atOnce && !action.byName;
        Gate::Step done = step;
        done.action.target = sight.word;
        if (sight.what == Lookout::Sight::Gone || sight.word == action.words.first() || call.next + 1 == call.steps.size()) {
            stepDone(done);
            return;
        }
        // What comes after it was meant for when it went well.
        call.done << Tools::report(done.action) + ": done";
        ++call.next;
        finishSteps(QStringLiteral("%1 came instead.").arg(Tools::quoted(sight.word, 80)), false);
    }

    // What was waited for is there, and gets its number: from then on it is a
    // click like any other, and nothing is approved because of the wait.
    void findAwaited(const Action &action) {
        if (call.before) {
            finishSteps(QStringLiteral("it may have been there all along. Look at it first."), false);
            return;
        }
        look(looking(), within([this, action](const Observation &observation, const QString &error) {
            if (!observation.isValid()) {
                finishSteps("there is no new picture: " + error, false);
                return;
            }
            // In the window it was meant for, or one that came up since.
            const Window &front = observation.window;
            const bool expected = front.isSame(keyboard)
                || (!byAddress(front.address, seen.windows).isValid() && (newFront || (front.pid == keyboard.pid && front.appClass == keyboard.appClass)));
            const bool whole = call.only || observation.complete;
            call.changed = call.changed || observation.changed;
            saw(observation);
            if (!expected) {
                finishSteps(QStringLiteral("another window came to the front. Look at it first."), false);
                return;
            }
            const QString name = Labels::plainName(action.target);
            const Element *there = action.byName ? theOneCalled(seen.elements, name) : whole ? onlyOne(seen.elements, name, name) : nullptr;
            if (!there && action.byName) {
                pickByName(action);
                return;
            }
            if (!there) {
                finishSteps(QStringLiteral("it is there, but not as the only control with exactly that name. Choose it by its number."), false);
                return;
            }
            call.steps[call.next].element = there->id;
            nextStep();
        }));
    }

    // The plan calls it something that isn't there exactly once. The small model picks the one
    // that is meant, and when it isn't sure the AI looks for itself.
    void pickByName(const Action &action) {
        const auto no = [this, action] {
            finishSteps(QStringLiteral("there is not exactly one control called %1 on the screen now. Look what is there, and choose by number.").arg(Tools::quoted(action.target, 80)), false);
        };
        QStringList names;
        QList<int> ids;
        for (const Element &element : std::as_const(seen.elements))
            if (canBeMeant(element) && element.enabled && !element.namedByValue && !element.name.trimmed().isEmpty()) {
                // What is in a field is nobody's business.
                names << element.role + ": " + element.name.simplified();
                ids << element.id;
            }
        if (!parts.decider || !parts.decider->looks() || names.isEmpty() || Gate::isPrivate(seen.window, parts.settings->privateApps())) {
            no();
            return;
        }
        parts.decider->pick(theirs(said), action.target, names, within([this, ids, no](int which, const QString &why) {
            jot(DebugLog::Omargo, QStringLiteral("the small model looked which control is meant: ") + why);
            if (which < 0 || !seen.known(ids.value(which))) {
                no();
                return;
            }
            call.steps[call.next].element = ids[which];
            nextStep();
        }));
    }

    // Why nothing in this window is read, for the AI. Empty when it may be.
    QString whyNotIn(const Window &window) const {
        if (!window.isValid())
            return QStringLiteral("that window is gone.");
        Gate::Step step;
        step.window = window;
        if (const Gate::Verdict verdict = pointingAt(window); verdict.answer == Gate::Refuse)
            return forTheModel(verdict, step);
        return mayLookAt(window) ? QString() : QStringLiteral("the user shows only the window in front.");
    }

    // Takes on to tell the user when something is done. The AI hears no more of it.
    void tellWhen(const QString &id, const QJsonObject &arguments, bool old) {
        const auto no = [this, id](const QString &why) { reply(id, {"Not done: " + why, {}}, false); };
        QString error;
        const Tools::Errand wanted = Tools::errand(arguments, seen, &error);
        if (wanted.ends) {
            q->stopAwaiting();
            reply(id, {QStringLiteral("Omargo looks out for nothing any more."), {}}, true);
            return;
        }
        if (old && arguments.contains("window")) {
            reply(id, {tooOld(), {}}, false);
            return;
        }
        if (!error.isEmpty()) {
            no(error);
            return;
        }
        const Window window = byAddress(wanted.window.isValid() ? wanted.window.address : keyboard.isValid() ? keyboard.address : seen.window.address, parts.hyprland->windows());
        if (const QString why = whyNotIn(window); !why.isEmpty()) {
            no(why);
            return;
        }
        Errand errand{nullptr, wanted.done, wanted.failed, withoutTags(wanted.say), theirs(said), window.address, Gate::isTerminal(window), spoken, window.title, parts.settings->provider()};
        if (errands.size() >= mostErrands && theSame(errand) == errands.end()) {
            no(QStringLiteral("Omargo looks out for %1 things already.").arg(mostErrands));
            return;
        }
        Lookout::Order order;
        order.window = window;
        order.most = longestErrand;
        order.calm = true;
        order.ready = [this] { return isQuiet(); };
        if (errand.ofCommand) {
            order.shell = parts.busyIn(window.pid);
            if (!order.shell.isValid())
                no(QStringLiteral("no command is running in that terminal that Omargo can follow. Say that to the user."));
            else
                takeOn(id, std::move(errand), order);
            return;
        }
        // What went wrong counts first, when both are there.
        order.words = errand.failed + errand.done;
        order.inPart = errand.failed;
        if (errand.done.isEmpty()) {
            no(QStringLiteral("give in done the words that will come up."));
            return;
        }
        parts.eyes->names(window, guarded([this, id, arguments, old, order, no, errand = std::make_shared<Errand>(std::move(errand))](const QList<Element> &elements, bool) {
            if (putsOff([this, id, arguments, old] { tellWhen(id, arguments, old); }))
                return;
            // They can have gone to another window while it was read.
            const Window now = byAddress(order.window.address, parts.hyprland->windows());
            if (const QString why = whyNotIn(now.isSame(order.window) ? now : Window()); !why.isEmpty()) {
                no(why);
                return;
            }
            QString text;
            const QString word = Lookout::among(errand->done, {}, order.window.title, elements, &text);
            if (elements.isEmpty()) {
                no(QStringLiteral("Omargo can't read what is in this window, so it can't tell when this is done. Say that to the user."));
            } else if (!word.isEmpty()) {
                // They hear it from the AI now, and once is enough.
                if (const auto same = theSame(*errand); same != errands.end()) {
                    errands.erase(same);
                    sayAwaited();
                }
                no(QStringLiteral("%1 is there already, in %2. If that is what they wait for, tell them now. Otherwise choose words that aren't there yet.")
                       .arg(Tools::quoted(word, 80), Tools::quoted(text, 120)));
            } else {
                // An older failure on the page is no news either.
                Lookout::Order rest = order;
                rest.words.removeIf([&](const QString &one) { return !Lookout::among({one}, {}, order.window.title, elements, nullptr, order.inPart).isEmpty(); });
                takeOn(id, std::move(*errand), rest);
            }
        }));
    }
    // The one that is looked out for already, when it is asked for once more.
    std::vector<Errand>::iterator theSame(const Errand &errand) {
        return std::find_if(errands.begin(), errands.end(), [&errand](const Errand &other) {
            return other.window == errand.window && other.done == errand.done && other.failed == errand.failed;
        });
    }
    void takeOn(const QString &id, Errand errand, const Lookout::Order &order) {
        if (const auto same = theSame(errand); same != errands.end())
            errands.erase(same);
        errand.lookout = std::make_unique<Lookout>(parts.hyprland, parts.eyes, [this](const Window &window) { return mayLookAt(window); }, parts.lookEvery);
        Lookout *lookout = errand.lookout.get();
        jot(DebugLog::Omargo, QStringLiteral("looks out in %1 for %2").arg(appOf(order.window), errand.ofCommand ? "the end of the command there" : "%1"), {order.words.join(" | ")});
        lookout->start(order, [this, lookout](const Lookout::Sight &sight) { cameUp(lookout, sight); });
        errands.push_back(std::move(errand));
        sayAwaited();
        didMore = true;
        const QString now = parts.settings->view() == "window" ? QStringLiteral("Omargo looks out for it whenever that window is in front, which is all the user shows.")
                                                               : QStringLiteral("Omargo looks out for it.");
        const QString outcome = now + QStringLiteral(" Say so in one short sentence and end your turn; the user can go on meanwhile.");
        if (base == "paused")
            parked = {id, outcome};
        else
            reply(id, {outcome, {}}, true);
    }

    bool isForgotten() const { return base == "paused" && sincePaused.hasExpired(parts.forgottenAfter); }
    // Nobody is busy with Omargo, and it isn't in the middle of something. Until
    // then nothing is read or told, so what a task shows stays as it is.
    bool isQuiet() const {
        return (!running || isForgotten()) && lookingOver != Closing && voicePhase.isEmpty() && !pressDown && !(q->m_wantsKeyboard && q->m_draft) && !parts.voice->speaking()
            && !(parts.speaker && parts.speaker->speaking()) && !parts.hyprland->locked();
    }

    // "The export is done. Shall I open it?" asks something, and says what nobody
    // knows of a command.
    static QString questionsIn(const QString &text) {
        // A full stop in "report.pdf" ends nothing.
        static const QRegularExpression question("(?:^|(?<=[.!?…]\\s)|(?<=[。！？]))(?:[^.!?…。！？]|[.!…](?!\\s|$))+[?？]");
        QStringList found;
        for (auto match = question.globalMatch(text); match.hasNext();)
            found << match.next().captured().trimmed();
        return found.join(' ');
    }
    // An answer that asks something, also with a remark behind the question.
    static bool asks(const QString &answer) {
        static const QRegularExpression between("(?<=[.!?…])\\s+");
        const QStringList sentences = Speaker::aloud(answer).split(between, Qt::SkipEmptyParts);
        return !questionsIn(sentences.mid(qMax<qsizetype>(0, sentences.size() - 3)).join(' ')).isEmpty();
    }
    // A window of a browser has more than one page. A title changes along with what
    // goes on in it, such as "45% - Export", but keeps some of its words, or says
    // itself what has come up.
    static bool isSamePage(const QString &then, const QString &now, const QString &came) {
        if (Labels::says(now, came))
            return true;
        static const QRegularExpression between("\\s+[-–—|·]\\s+");
        QStringList was = then.split(between, Qt::SkipEmptyParts), is = now.split(between, Qt::SkipEmptyParts);
        // What the app is called stands behind every title, and what the site is called
        // before that.
        int common = 0;
        for (; was.size() > 1 && is.size() > 1 && was.last() == is.last(); ++common) {
            was.removeLast();
            is.removeLast();
        }
        if (common > 1 || was == is)
            return true;
        QStringList own = Labels::words(was.join(' '));
        own.removeIf([](const QString &word) { return word.front().isDigit(); });
        // Only a number says nothing about which page it was.
        const QStringList there = Labels::words(is.join(' '));
        return own.isEmpty() || std::any_of(own.begin(), own.end(), [&there](const QString &word) { return word.size() > 2 && there.contains(word); });
    }

    void cameUp(const Lookout *lookout, const Lookout::Sight &sight) {
        const auto which = std::find_if(errands.begin(), errands.end(), [lookout](const Errand &errand) { return errand.lookout.get() == lookout; });
        if (which == errands.end())
            return;
        const Errand errand = std::move(*which);
        errands.erase(which);
        // It is still busy telling this.
        const_cast<Errand &>(errand).lookout.release()->deleteLater();
        sayAwaited();
        const bool leaves = running, waited = q->m_toldToWait;
        // One thing makes way for the other, and a strip stays for that.
        undecided = strip;
        const auto decided = qScopeGuard([this] {
            undecided = false;
            arrange();
        });
        if (leaves) {
            if (engine)
                engine->interrupt();
            writeDown();
            if (!unsure)
                record("stopped", q->m_request);
            jot(DebugLog::Omargo, QStringLiteral("gives up what waited for the user, who never came back to it"));
            certain(false);
            // Nobody said anything to it just now.
            const QElapsedTimer before = sinceDone;
            end("hidden");
            sinceDone = before;
        }

        static const QHash<int, QString> how{{int(Lookout::Sight::Word), "%1 came up"}, {int(Lookout::Sight::Gone), "%1 is gone"}, {int(Lookout::Sight::Ended), "the command has ended"},
                                             {int(Lookout::Sight::Closed), "the window was closed"}, {int(Lookout::Sight::TooLate), "it took too long"}};
        noteStep(QStringLiteral("stopped looking out, and tells you: ") + how.value(int(sight.what)), {sight.word});

        const QString first = asItIs(Labels::shown(errand.done.value(0, errand.failed.value(0))));
        QString text, more;
        switch (sight.what) {
        case Lookout::Sight::Word:
        case Lookout::Sight::Gone:
            more = tr("What came up: “%1”.").arg(asItIs(Labels::shown(sight.text, 120)));
            if (!isSamePage(errand.title, sight.window.title, sight.word)) {
                text = tr("“%1” came up, but that window shows something else than when you asked. Have a look whether this is what you meant.").arg(asItIs(Labels::shown(sight.word)));
                break;
            }
            if (errand.failed.contains(sight.word))
                text = tr("This may have gone wrong.");
            else
                text = errand.say.isEmpty() ? tr("“%1” came up.").arg(asItIs(Labels::shown(sight.word))) : errand.say;
            break;
        case Lookout::Sight::Ended:
            // Aloud as well, and before what the AI thought would be so by then.
            text = (tr("The command has ended. Whether it worked is on its screen.") + ' ' + questionsIn(errand.say)).trimmed();
            break;
        case Lookout::Sight::Closed:
            text = errand.ofCommand ? tr("The terminal is closed, so the command has ended.")
                                    : tr("The window in which I looked out for “%1” is closed, so I can't tell any more whether it is done.").arg(first);
            break;
        case Lookout::Sight::Still: // An errand waits for hours, moving or not.
        case Lookout::Sight::TooLate:
            text = errand.ofCommand ? tr("That command is still running after 12 hours, so I stopped looking out for it.")
                                    : tr("“%1” hasn't come up in 12 hours, so I stopped looking out for it.").arg(first);
            break;
        }
        if (leaves)
            more = (more + "\n\n" + (!q->m_waitsFor.isEmpty() ? tr("I stopped with what you asked before this.") + ' ' + q->m_waitsFor : waited ? tr("I stopped with what you asked before this, because you had said to wait.")
                                            : tr("I stopped with what you asked before this, because you had taken over."))).trimmed();
        tell(text.isEmpty() ? std::exchange(more, {}) : text, more, errand);
    }

    // Tells the user something they asked for earlier. They may be typing
    // somewhere else, so the keyboard stays where it is.
    void tell(const QString &text, const QString &more, const Errand &errand) {
        away.stop();
        isAskedHere();
        // What they may still be reading stays above it.
        QStringList all;
        if (base == "problem")
            all << asItIs(q->m_problem.value("message").toString());
        else if (base == "done" && reading)
            all << q->m_answer;
        all.removeAll(QString());
        if (all.isEmpty())
            set(&Assistant::m_request, errand.request, &Assistant::requestChanged);
        setAnswer((all << text << more).filter(QRegularExpression("\\S")).join("\n\n"));
        reading = true;
        // A yes is about the last that was asked, or else about what nobody
        // answered: that stays above it.
        const bool another = asks(text);
        if (another)
            undone.clear();
        askedBack = another || leftIt;
        sinceTold.start();
        setState("done");
        // Not what was on the screen.
        parts.history->add("answer", text);
        if (errand.aloud && parts.speaker && parts.speaker->available() && parts.settings->speaks() && parts.voice->obstacle() != "taken")
            parts.speaker->say(text, errand.ai != parts.settings->provider());
        if (!errand.forTheAi)
            return;
        toldLately << QStringLiteral("(At %1 Omargo told the user what you had it look out for: %2. They had asked for that with: %3.)")
                          .arg(QDateTime::currentDateTime().toString("HH:mm"), Tools::quoted(text, 200), Tools::quoted(errand.request, 200));
        toldLately = toldLately.mid(qMax<qsizetype>(0, toldLately.size() - 3));
    }

    void sayAwaited() {
        QString now;
        if (!errands.empty()) {
            const Errand &first = errands.front();
            now = first.ofCommand ? tr("the end of a command") : tr("“%1”").arg(Labels::shown(first.done.value(0), 24));
            if (errands.size() > 1)
                now = tr("%1 and more").arg(now);
        }
        set(&Assistant::m_awaited, now, &Assistant::awaitedChanged);
    }
    // Somebody said to stop while nothing else was going on.
    void stopLookingOut(QString was) {
        if (was.isEmpty())
            return;
        q->stopAwaiting();
        setAnswer(tr("OK, I won't tell you about %1 any more.").arg(asItIs(was)));
        reading = false;
        setState("done");
        if (!q->m_wantsKeyboard)
            away.start(4000);
    }

    void silence() {
        // Dismissed before holding the shortcut counted as talking: letting go
        // of it does nothing any more.
        if (holding.isActive()) {
            holding.stop();
            tap = NoTap;
        }
        if (voicePhase.isEmpty())
            return;
        // Also while it is being turned into text: nobody wants it any more.
        parts.voice->cancel();
        setVoicePhase({});
        if (talk.on)
            q->stop();
        keepListening();
    }

    // — One pointer, which is Omargo's arrow while it is in control —

    RealPointer ordinary;
    QTimer follows, leaves;
    // The monitor that the arrow has been drawn on. On another one it has yet to be.
    QRect drawnOn;
    int followed = 0;
    // It was somewhere else the last time as well.
    bool strayed = false;
    // The step that the hands are at is one with the mouse.
    bool pointing = false;

    // Where the pointer is. Until the arrow is there both are, on the same spot.
    void takePointer() {
        leaves.stop();
        set(&Assistant::m_pointerLeaving, false, &Assistant::pointerLeavingChanged);
        if (q->m_pointerVisible)
            return;
        const std::optional<QPoint> at = parts.hyprland->cursor();
        if (!at)
            return;
        movePointer(*at);
        set(&Assistant::m_pointerVisible, true, &Assistant::pointerVisibleChanged);
        strayed = false;
        follows.start();
    }
    void movePointer(const QPointF &to) {
        if (!drawnOn.contains(qFloor(to.x()), qFloor(to.y())))
            showOrdinary();
        set(&Assistant::m_pointer, to, &Assistant::pointerChanged);
    }
    void showOrdinary() {
        drawnOn = {};
        ordinary.show();
    }
    // The ordinary one is back before the arrow is gone.
    void releasePointer() {
        follows.stop();
        leaves.stop();
        showOrdinary();
        set(&Assistant::m_pointerVisible, false, &Assistant::pointerVisibleChanged);
        set(&Assistant::m_pointerLeaving, false, &Assistant::pointerLeavingChanged);
    }
    // Hyprland takes the pointer along to another window or workspace, and an app
    // can move it too. What the user does with the mouse between two steps shows here
    // as well, and then they have it back.
    void followPointer() {
        // While these are at it they notice that themselves.
        if (parts.hands->busy() && pointing)
            return;
        // Nothing tells that the screen was locked.
        if (++followed % 5 == 0 && parts.hyprland->locked()) {
            releasePointer();
            return;
        }
        const std::optional<QPoint> at = parts.hyprland->cursor();
        if (!at)
            return;
        if ((*at - q->m_pointer).manhattanLength() <= 3) {
            strayed = false;
        } else if (std::exchange(strayed, true) || !news.isValid() || news.hasExpired(500)) {
            // Nothing took it there, or it still isn't where it is going.
            releasePointer();
        } else {
            movePointer(*at);
        }
    }

    // What Omargo has over the screen itself, for a close look at one spot: what is
    // under it is shown instead, or the arrow could hide the very word that a
    // question is about. A menu of the desktop is in no window, and would go with it.
    QList<QRect> covering(const QPoint &spot) const {
        QList<QRect> found;
        for (const QRect &part : panel)
            found << part;
        if (q->m_pointerVisible && overlay.isEmpty() && arrow().intersects(Eyes::closeTo(spot)))
            found << arrow();
        return found;
    }

    // The arrow itself, with the edge around it.
    QRect arrow() const { return {q->m_pointer.toPoint() - QPoint(4, 4), QSize(44, 44)}; }

    // — The user takes over —

    // The Enter that sent something from the window with the steps, or pressed
    // "Go on" there, is heard by userKey() as well.
    QElapsedTimer sinceToldHere;
    void toldHere() {
        keyPause.stop();
        sinceToldHere.start();
    }

    // While a question is open they can go on elsewhere, so what the yes is for may be
    // different by then: the line in a terminal, or the field that has the keyboard.
    // Unset: nobody can tell where.
    void theyWereIn(const std::optional<QList<Window>> &windows) {
        emptied.clear();
        if (!windows)
            anyLineChanged();
        else
            for (const Window &window : *windows)
                lineChanged(window);
        doubt = std::max(doubt, Check);
    }

    void userKey(bool types) {
        // With the AI still thinking they may do what they like. The Enter that sent the
        // request is told of here as well.
        if (!following && types && !q->m_wantsKeyboard) {
            if (isLookingOver())
                theyAreBusy();
            if (letGo.isValid() && letGo.elapsed() > stillThatKey)
                theyWentOn();
            return;
        }
        byHand.start();
        // Talking to Omargo isn't taking over from it.
        if (q->m_wantsKeyboard || pressDown || (sinceToldHere.isValid() && sinceToldHere.elapsed() < stillThatKey))
            return;
        if (base == "confirming")
            theyWereIn(parts.hyprland->knownWindows());
        // With the user holding Ctrl, what is being typed now would be shortcuts.
        if (parts.hands->busy())
            pause();
        // A moment later, since it may turn out to be Omargo's own shortcut.
        else if (types || base == "acting")
            keyPause.start();
    }

    // Not the user but the desktop itself is in the way. Nothing is pressed on a guess, or
    // a second time because nobody knows whether the first got there: the task waits
    // until the user says to go on, and then the AI looks how far it got. What Omargo
    // does without one stops here.
    void standStill(const QString &why) {
        parts.hands->halt();
        if (call.instant || call.compact || (call.whole && !connected)) {
            finishSteps(why, false);
            return;
        }
        pause(false, why);
    }
    // What a step has to know first. Unset when nobody can tell, and then the task has
    // been made to wait already.
    std::optional<QList<Window>> windowsForStep() {
        auto windows = parts.hyprland->knownWindows();
        if (!windows)
            standStill(noAnswer());
        return windows;
    }
    std::optional<QString> menuForStep() {
        auto menu = parts.hyprland->overlay();
        if (!menu)
            standStill(noAnswer());
        return menu;
    }
    static QString noAnswer() { return tr("Your desktop doesn't answer right now."); }
    static QString nothingStopsIt() { return tr("Omargo can't tell when you press Escape or use the mouse, so it touches nothing."); }

    void pause(bool byWord = false, const QString &why = {}) {
        keyPause.stop();
        if (!running || (base != "acting" && base != "thinking"))
            return;
        if (lookingOver == Mending) {
            leaveItAtThat(byWord ? QStringLiteral("you said to wait") : why.isEmpty() ? QStringLiteral("you took over") : why);
            return;
        }
        moveOn();
        held = cutShort = false;
        approved.clear();
        // A menu that is open from here on may be the user's.
        opener = {};
        set(&Assistant::m_clickThrough, false, &Assistant::clickThroughChanged);
        parts.hands->halt();
        releasePointer();
        still.stop();
        slow.stop();
        record("stopped", !why.isEmpty() ? why : byWord ? tr("You said to wait") : tr("You used the mouse or keyboard"));
        if (why.isEmpty())
            jot(DebugLog::You, byWord ? QStringLiteral("said to wait, so Omargo waits") : QStringLiteral("took over, so Omargo waits"));
        else
            noteStep(QStringLiteral("waits: ") + why);
        sincePaused.start();
        q->m_toldToWait = byWord;
        q->m_waitsFor = why;
        q->m_missesName = false;
        waitsUntil = Voice::now() + saysMoreWithin;
        setState("paused");
        if (!why.isEmpty())
            sayAloud(why);
    }

    // Stops halfway a step, until the user is done with the panel.
    void hold() {
        cutShort = parts.hands->busy() && (doing == Action::Type_ || doing == Action::Key);
        held = true;
        moveOn();
        still.stop();
        parts.hands->halt();
    }

    // Goes on with a step that was waiting for the user to finish with the panel.
    void release() {
        interjecting = false;
        if (!held || !running)
            return;
        held = false;
        // Half a text isn't typed again from the start.
        if (cutShort)
            finishSteps(QStringLiteral("the user had something to say, and the typing stopped halfway. See how far it got."), false);
        else
            startActing();
    }
};

Assistant::Assistant(const Parts &parts, QObject *parent) : QObject(parent), d(new Private(this, parts)) {}

Assistant::~Assistant() { delete d; }

void Assistant::letModelChoose(bool always) { d->modelChooses = always; }

bool Assistant::busy() const { return d->running; }

void Assistant::press(bool down) {
    d->pressDown = down;
    d->keyPause.stop();
    const bool canTalk = d->parts.voice->available();
    if (down) {
        d->pressedFor.start();
        if (m_listening || (canTalk && d->parts.settings->talking() == "always")) {
            d->tap = Private::Listen;
            if (!d->running)
                prepare();
        } else {
            d->tap = m_wantsKeyboard ? Private::Toggle : Private::NoTap;
            if (!m_wantsKeyboard)
                show();
        }
        // With the microphone open there is nothing to hold it down for, unless
        // another app has it, or a question can't be answered over other sound.
        if (canTalk && (!m_listening || d->parts.voice->obstacle() == "taken" || d->base == "confirming"))
            d->holding.start();
        return;
    }
    const bool talked = d->voicePhase == "listening";
    const bool tapped = !talked && (!m_listening || d->pressedFor.elapsed() < holdToTalk);
    d->holding.stop();
    const Private::Tap tap = std::exchange(d->tap, Private::NoTap);
    if (talked)
        finishListening();
    else if (tapped && tap == Private::Toggle)
        toggle();
    else if (tapped && tap == Private::Listen)
        listen(!m_listening);
}

void Assistant::setIndicated(bool indicated) {
    d->indicated = indicated;
    d->judgeShown();
}

void Assistant::toggle() {
    if (!m_wantsKeyboard)
        show();
    else
        hide();
}

void Assistant::show() {
    d->away.stop();
    if (!m_wantsKeyboard)
        d->jot(DebugLog::You, QStringLiteral("opened the panel, while it was %1").arg(d->base));
    if (!d->running || !m_shown)
        d->monitorAsked = d->focusedMonitor();
    if (!d->uninvited)
        d->invite(d->monitorAsked);
    if (!d->running) {
        d->rememberCaller();
        if (!d->strip)
            d->showOn(d->monitorAsked);
        // The answer that is there stays until there is a new request.
        if (d->base == "hidden")
            d->setState(m_answer.isEmpty() ? "ready" : "done");
        else if (d->base == "problem")
            d->setState("ready");
    } else if (d->base == "acting" || d->base == "thinking") {
        d->interjecting = true;
        // What is still to be typed would end up in the panel.
        if (d->parts.hands->busy() && (d->doing == Action::Type_ || d->doing == Action::Key))
            d->hold();
    }
    d->setKeyboard(true);
}

void Assistant::hide() {
    d->silence();
    d->setKeyboard(false);
    if (d->running) {
        d->release();
        return;
    }
    // What the AI has to say comes all the same, but it does nothing more unasked.
    if (d->lookingOver == Private::Closing)
        d->busySince = true;
    // Next time starts with an empty field, not with an old problem.
    d->away.stop();
    d->forgetLeft();
    d->setAnswer({});
    d->set(&Assistant::m_request, QString(), &Assistant::requestChanged);
    m_progress.clear();
    d->setState("hidden");
}

void Assistant::putAway() {
    d->dismissed = d->way == "bar";
    hide();
    // While a task runs it waits for that: what is about to be clicked would move.
    d->arrange();
}

void Assistant::ask(const QString &text) {
    if (const QString request = text.trimmed(); !request.isEmpty()) {
        if (d->running)
            d->toldHere();
        d->noteWrong(request);
        const Instant::Noted noted = d->notedIn(request);
        if (!noted.rest.isEmpty() && d->isLogged())
            d->parts.debug->mark(noted.words);
        d->take({noted.rest.isEmpty() ? request : noted.rest});
    }
}

void Assistant::Private::take(const Part &part) {
    const QString &request = part.text;
    // Nobody waits for that, and with it out of the way this is a request like any other.
    if (lookingOver == Mending) {
        notLookedOver = true;
        leaveItAtThat(QStringLiteral("you asked for something else"), true);
    }
    if (lookingOver == Closing) {
        const Instant::Command plain = known(request, parts.hyprland->windows());
        if (plain.own == "stop" || Instant::word(request) == Instant::Word::Stop) {
            leaveItAtThat(QStringLiteral("you stopped it"));
            return;
        }
        // It may well be about dinner, and that is no reason to cut the AI off, which has
        // about a second to go. What Omargo can do by itself, or began already, needn't
        // wait for that.
        if (part.overheard && !Instant::isAddressed(request) && !plain.isValid() && !(hearing && early.isValid()) && !weighed(request)) {
            afterwards << part;
            noteWhere(&afterwards.last());
            return;
        }
    }
    if (!running) {
        // It comes from the command line when nothing is open. What Omargo does itself
        // doesn't make the strip come, and for the rest it does so at once, without
        // the small panel before it. Without either there is nothing to see yet.
        const auto decided = qScopeGuard([this] {
            undecided = false;
            arrange();
            letThemGoOn();
        });
        // Someone who talks goes on with what they were doing.
        if (part.overheard || (base == "hidden" && (way == "off" || dismissed))) {
            rememberCaller();
        } else if (base == "hidden") {
            undecided = uninvited = way == "bar";
            q->show();
            uninvited = false;
        }
        isAskedHere();
        // What nobody answered in time is asked again, and only done after that.
        if (!undone.isEmpty() && (!part.overheard || part.alone)) {
            if (Instant::agrees(request, asked.title, askedNames) || (throwsAway && Instant::saving(request) == Instant::Saving::Leave)) {
                begin(std::exchange(undone, {}));
                return;
            }
            if (Instant::word(request) == Instant::Word::No) {
                q->hide();
                return;
            }
        }
        begin({part});
        return;
    }
    // It was a question that was cut off, and no answer.
    cutOff = false;
    // More to go on for the task that is running. It may just be a stop.
    if (declines(request))
        return;
    const Instant::Command command = known(request, parts.hyprland->windows());
    if (command.own == "stop" || Instant::word(request) == Instant::Word::Stop) {
        q->stop();
        return;
    }
    // Said into the room, and not to Omargo by name. While it waits for them, only
    // what is for Omargo comes this far.
    // What had to be sorted first was said before that, so it is no answer, and no "go on".
    const bool waits = base == "confirming" || base == "paused", before = part.meant && waits;
    const bool aside = part.overheard && (before || !waits) && !Instant::isAddressed(request);
    if ((!aside || part.alone) && isOnlySetting(command, request)) {
        if (shutOut())
            return;
        keepRequest(request);
        if (command.own == "bar") {
            moveBar(command.value == "away");
            return;
        }
        const OwnSettings::Change change = changeOwn(command);
        if (!running) {
            // Some models are elsewhere, and then this was the end of the task.
            tell(change, q->m_answer);
            return;
        }
        const QString told = change.isPossible() ? change.say : change.why;
        QStringList all = meanwhile.split("\n\n", Qt::SkipEmptyParts);
        all.removeAll(told);
        meanwhile = (all << told).join("\n\n");
        if (base == "confirming") {
            noteOnQuestion(told);
            // The question is still there, and so is the time for it.
            if (command.setting == "mark")
                giveSeconds();
        } else {
            setStep(told);
            setKeyboard(false);
            if (base != "paused")
                release();
        }
        return;
    }
    // No AI hears of what is added to these. The short way is for one request, so
    // with more to it all of it takes the usual one.
    if (call.instant || call.whole || compact.isValid() || looksAgain) {
        if (aside && !part.alone)
            return;
        static const QRegularExpression no("^\\W*(no|nope|nee|never ?mind|forget it|laat maar|toch niet|niet doen)([\\s,]+(thanks|thank you|bedankt|dank je|dank je wel))?\\W*$",
                                           QRegularExpression::CaseInsensitiveOption);
        const QList<Part> all = said + QList<Part>{part};
        if (no.match(request).hasMatch() || Instant::word(request) == Instant::Word::No) {
            if (base == "confirming")
                q->confirm(false);
            else
                q->stop();
            return;
        }
        const QString begun = call.compact && call.began ? QStringLiteral("(Omargo has already begun with this part itself: %1. See how far it got.)").arg(note)
            : looksAgain == doneTalking()                 ? QStringLiteral("(You have begun with this already, while they were still talking. What you did for it is done, so don't do that twice.)")
                                                          : QString();
        end("ready");
        already = begun;
        carried = meanwhile;
        goesOn = true;
        begin(all);
        return;
    }
    if (isToBeSorted(part)) {
        sortFirst(part);
        return;
    }
    const Decider::Meant meant = part.meant.value_or(Decider::Meant::Unsure);
    if (meant == Decider::Meant::Talk && aside)
        return;
    if (meant == Decider::Meant::HowFar) {
        if (!before)
            setKeyboard(false);
        sayHowFar(part.spoken);
        if (!before)
            release();
        return;
    }
    // Said into the room, that is for the AI to weigh.
    if (meant == Decider::Meant::Stop && !aside) {
        // They may be saying the next thing by now, and that isn't what they stopped.
        const QScopedValueRollback now(hearing, hearing || part.spoken);
        q->stop();
        return;
    }
    // What it turns out to be about isn't in the first words any more.
    lesson.clear();
    const bool corrects = Instant::beginsWithNo(request) || meant == Decider::Meant::Correct || meant == Decider::Meant::Stop;
    if (aside) {
        // The AI hears of it, and the rest goes on as it was: it may be about
        // this, and it may be about dinner. A no costs only a look to be sure, and
        // going on after one that was meant could do what they don't want.
        said << part;
        noteWhere(&said.last());
        if (engine && sent) {
            Engine::Message passed = forTheAi({part}, !unsure);
            passed.text += whereTheyPoint(said.last());
            // Right after the request it may well be the rest of that.
            passed.aside = !corrects && calls > 0;
            engine->steer(passed);
        }
        if (!unsure)
            sayHeard();
        if (corrects && !before)
            makeWay();
        else if (corrects && base == "paused")
            outdated = sent && !serving;
        return;
    }
    // A question about what they just said no to is answered with that.
    const bool staysOpen = before && !(corrects && base == "confirming");
    certain();
    writeDown();
    stray = false;
    leftIt = false;
    isAskedHere();
    spoken = part.spoken;
    keepRequest(request);
    said << part;
    said.last().overheard = false;
    noteWhere(&said.last());
    if (cookies == "accept" && saidToRefuse(true))
        cookies.clear();
    if (!request.isEmpty())
        set(&Assistant::m_request, request, &Assistant::requestChanged);
    if (engine && sent) {
        Engine::Message passed = forTheAi({part}, true);
        passed.text += whereTheyPoint(said.last());
        engine->steer(passed);
    }
    // What comes of a correction is for the AI to say anew.
    if (corrects || (base == "paused" && q->m_toldToWait && !before))
        forgetPlan();
    if (staysOpen) {
        if (corrects)
            outdated = sent && !serving;
        sayHeard();
        return;
    }
    setKeyboard(false);
    if (base == "confirming") {
        if (!corrects)
            unanswered = Instead;
        q->confirm(false);
    } else if (base == "paused") {
        const bool instead = corrects || q->m_toldToWait;
        q->resume();
        // What came in meanwhile isn't done, and neither is what is still to come of it.
        outdated = instead && sent && !serving;
    } else if (corrects || soon.isActive()) {
        // The AI can't do anything with it before a wait is over.
        interjecting = false;
        makeWay();
        release();
    } else {
        release();
        sayHeard();
    }
}

// What was still lined up isn't what they want, so the AI goes on from here with
// what they said. The step in hand is finished first, unless that is waiting.
void Assistant::Private::makeWay() {
    outdated = !queue.isEmpty() || (sent && !serving);
    if (!call.open)
        return;
    if (soon.isActive() || call.steps.value(call.next).type == Action::Wait) {
        finishSteps(hadSomethingToSay, false);
    } else {
        call.corrected = true;
        sayUpcoming();
    }
}

// Where the user is now. A panel that they type in or read stays where it is.
void Assistant::Private::isAskedHere() {
    monitorAsked = q->m_wantsKeyboard ? q->m_screen : focusedMonitor();
    if (!strip && (!q->m_shown || q->m_state == "hearing"))
        showOn(monitorAsked);
}

// Said while a task runs, so it is for when that is over.
void Assistant::Private::moveBar(bool away) {
    if (!away)
        invite(monitorAsked);
    dismissed = away;
    const QString told = away ? (strip ? tr("The command bar goes when this is done") : tr("The command bar is away"))
                              : (strip ? tr("The command bar is there") : tr("The command bar comes when this is done"));
    if (base == "confirming") {
        noteOnQuestion(told);
        return;
    }
    setStep(told);
    setKeyboard(false);
    if (base != "paused")
        release();
}

void Assistant::listen(bool on) {
    d->willListen = false;
    if (on == m_listening)
        return;
    // Right after the start nobody knows yet whether the AI understands speech by itself.
    if (on && !d->parts.voice->available() && d->parts.providers->isLooking()) {
        d->willListen = true;
        d->parts.providers->whenKnown([this] {
            // Whoever has begun to type since would lose the panel.
            if (std::exchange(d->willListen, false) && !m_wantsKeyboard)
                listen(true);
        });
        return;
    }
    // Then the microphone never stays open. For the icon in the bar, as for the panel's own
    // microphone, a click is for one thing to say, and the next click is the end of that.
    if (on && d->parts.settings->talking() == "held") {
        if (d->voicePhase == "listening")
            finishListening();
        else
            startListening();
        return;
    }
    d->jot(DebugLog::Omargo, on ? QStringLiteral("starts listening") : QStringLiteral("stops listening"));
    d->silence();
    d->dozing.stop();
    d->deafened.clear();
    d->strays.clear();
    m_nameFirst = false;
    if (!on) {
        d->set(&Assistant::m_listening, false, &Assistant::listeningChanged);
        if (d->talk.on)
            stop();
        d->parts.voice->cancel();
        d->unheard.clear();
        const bool nothingToSee = m_state == "hearing";
        if (nothingToSee && !d->running)
            hide();
        else
            d->publish();
        return;
    }
    if (!d->parts.voice->available()) {
        if (!d->running)
            d->problem(d->parts.voice->missing(), {});
        return;
    }
    if (!d->running)
        d->rememberCaller();
    d->isAskedHere();
    d->set(&Assistant::m_listening, true, &Assistant::listeningChanged);
    d->invite(d->monitorAsked);
    if (!d->running && d->base != "done" && !m_draft)
        hide();
    else
        d->setKeyboard(d->running ? m_wantsKeyboard : false);
    if (d->parts.hyprland->locked())
        d->dozing.start();
    else
        d->parts.voice->start(Voice::Always);
    // It may have failed at once.
    d->publish();
    if (m_listening && !d->running)
        prepare();
}

void Assistant::prepare() {
    if (d->running || d->parts.hyprland->locked() || !d->attach(true))
        return;
    d->sincePrepared.start();
    // Loaded for this, it would have to be loaded all over again for that.
    if (!d->parts.providers->isTryingOut())
        d->engine->warmUp();
    d->parts.hands->getReady();
    // The first look at an app's controls is the slow one; have it over with.
    d->parts.eyes->look(d->looking(), [](const Observation &, const QString &) {});
}

void Assistant::startListening() {
    // Whoever is there may be anybody.
    bool known = true;
    if (d->parts.hyprland->locked(&known)) {
        if (known)
            return;
        d->closeWhenLocked();
    }
    // Also stops what is being typed, as the shortcut does.
    if (!m_wantsKeyboard)
        show();
    if (!d->parts.voice->available()) {
        if (!d->running)
            d->problem(d->parts.voice->missing(), {});
        return;
    }
    d->hush();
    if (d->talk.on)
        d->theyAreDone();
    d->setVoicePhase("listening");
    d->parts.voice->start(Voice::Held, m_listening);
    if (!d->running)
        prepare();
}

void Assistant::finishListening() {
    if (d->voicePhase != "listening")
        return;
    d->setVoicePhase("transcribing");
    d->parts.voice->finish();
}

void Assistant::stop() {
    // Whether there was anything else to stop.
    const bool closing = d->lookingOver == Private::Closing, idle = !d->running && !closing && d->voicePhase.isEmpty() && !(d->parts.speaker && d->parts.speaker->speaking());
    if ((!d->running || d->isOnItsWay()) && !d->drawn.isEmpty())
        clearMarks();
    d->parts.hands->halt();
    d->parts.eyes->cancel();
    d->releasePointer();
    d->hush();
    // What they said has been heard by then, so this would be the next thing.
    if (!d->hearing)
        d->silence();
    d->willListen = false;
    d->forgetSorting();
    // The answer to what they asked stays.
    if (d->lookingOver == Private::Mending) {
        d->leaveItAtThat(QStringLiteral("you stopped it"));
        return;
    }
    d->leaveItAtThat(QStringLiteral("you stopped it"));
    if (d->talk.on && !d->hearing)
        d->stopped = d->talk.turn;
    d->dropTalk(false);
    // What was said before it isn't done after it, though it takes a moment to be text. Not
    // when it only ends what is read out, and when it was said, the rest came after it.
    if (!d->hearing && (d->running || closing || idle))
        d->forgetSaid();
    if (idle)
        d->stopLookingOut(m_awaited);
    if (!d->running) {
        d->sayWhatWasLost();
        return;
    }
    if (d->engine)
        d->engine->interrupt();
    // A recording that is about to begin isn't one they still want.
    if (d->parts.recorder)
        d->parts.recorder->giveUp([this] {
            const QString still = tr("The screen is still being recorded. Say \u201cstop the screen recording\u201d to end it.");
            if (d->running)
                d->meanwhile = d->meanwhile.isEmpty() ? still : d->meanwhile + "\n\n" + still;
            else
                d->problem(still, {});
        });
    d->writeDown();
    if (!d->unsure)
        d->record("stopped", m_request);
    d->jot(DebugLog::Omargo, QStringLiteral("was stopped, while it was %1").arg(d->base));
    d->certain(false);
    d->forgetLeft();
    const QString lost = std::exchange(d->deafened, {});
    d->setAnswer(d->withMeanwhile(lost.isEmpty() ? tr("Stopped.") : tr("Stopped.") + "\n\n" + lost));
    d->reading = !lost.isEmpty() || !d->meanwhile.isEmpty();
    d->end("done");
    if (!m_wantsKeyboard)
        d->away.start(4000);
}

void Assistant::pause() {
    // At a question there is nothing to wait with, but they do want time for it.
    if (d->running && d->base == "confirming")
        d->giveTime();
    d->pause(true);
    // The press on the button for it was heard first, as taking over.
    if (d->base != "paused" || m_toldToWait)
        return;
    m_toldToWait = true;
    emit stateChanged();
}

void Assistant::resume() {
    if (!d->running || d->base != "paused")
        return;
    d->jot(DebugLog::You, QStringLiteral("said to go on"));
    d->toldHere();
    d->interjecting = d->held = false;
    d->rememberCaller();
    d->isAskedHere();
    d->parts.hands->forgetPointer();
    // The user may have gone to another field.
    d->doubt = std::max(d->doubt, Private::Check);
    d->setKeyboard(false);
    d->setState("thinking");
    d->progress();
    // Whatever the user did to the line of a terminal, it isn't known now.
    d->emptied.clear();
    // From Omargo's own window there is no telling which one they were in before.
    if (const auto windows = d->parts.hyprland->knownWindows()) {
        const bool anyOfThem = !windows->isEmpty() && isSidebar(windows->first());
        for (const Window &window : anyOfThem ? *windows : windows->first(qMin<qsizetype>(windows->size(), 1)))
            d->lineChanged(window);
    } else {
        d->anyLineChanged();
    }
    d->leaveSidebar();
    const QString why = QString(!m_waitsFor.isEmpty() ? "Omargo had to wait halfway: " + m_waitsFor + " The last step may have been done or not. The user has now said to go on." : m_toldToWait ? "The user said to wait for a moment, and now you can go on." : "The user took over the mouse or keyboard for a moment and has now said to go on.")
        + " Look at the screen as it is now and do what is left.";
    QString id = d->call.open ? d->call.id : QString();
    if (d->call.instant) {
        d->startActing();
        return;
    }
    if (const auto before = std::exchange(d->looksAgain, {})) {
        d->call = {};
        d->sendRequest(*before, false);
        return;
    }
    if (d->compact.isValid()) {
        // Nobody knows how far a press or a text got, so that isn't done again.
        const bool began = d->call.began;
        d->leaveCompact();
        d->call = {};
        if (began)
            d->problem(!m_waitsFor.isEmpty() ? tr("Omargo had to wait halfway and left it there. See how far it got.")
                       : m_toldToWait ? tr("You said to wait halfway, so Omargo left it there. See how far it got.") : tr("You took over halfway, so Omargo left it there. See how far it got."), {});
        else
            d->sendRequest({}, false);
        return;
    }
    if (d->call.ahead) {
        d->call = {};
        d->sendRequest('(' + why + ')', false);
        return;
    }
    QStringList told = d->call.done;
    d->late = why;
    d->call = {};
    if (const auto [answered, outcome] = std::exchange(d->parked, {}); !answered.isEmpty()) {
        id = answered;
        told << outcome;
    }
    // Calls that came in meanwhile are about a screen of before that.
    if (id.isEmpty() && !d->serving && !d->queue.isEmpty()) {
        id = d->queue.takeFirst().id;
        d->serving = true;
    }
    for (const Private::Waiting &other : std::exchange(d->queue, {}))
        d->engine->answerTool(other.id, {!m_waitsFor.isEmpty() ? QStringLiteral("Not done: Omargo had to wait in the meantime.")
                                                   : m_toldToWait ? QStringLiteral("Not done: the user said to wait in the meantime.") : QStringLiteral("Not done: the user took over in the meantime."), {}}, false);
    // Without a call to answer the model is still thinking; its next step is
    // checked against the screen like any other.
    if (!id.isEmpty())
        d->lookAfterwards(id, told);
    else if (!d->serving)
        d->late.clear();
}

void Assistant::confirm(bool yes) {
    if (!d->running || d->base != "confirming")
        return;
    d->countdown.stop();
    // It may still have to be said, a while after it came on the screen.
    d->hush();
    // Whoever had opened the panel to say something has answered this instead.
    d->interjecting = false;
    const Gate::Verdict asked = d->asked;
    const auto unanswered = std::exchange(d->unanswered, Private::Answered);
    d->leftIt = unanswered == Private::TooLate;
    d->set(&Assistant::m_confirmation, QVariantMap(), &Assistant::confirmationChanged);
    d->record(yes ? "confirmed" : unanswered == Private::Answered ? "declined" : "unanswered", asked.title, d->askedIn, d->askedFor);
    d->jot(DebugLog::You, d->leftIt ? QStringLiteral("didn't answer in time, so it isn't done")
                                    : yes ? QStringLiteral("said yes") : unanswered == Private::Instead ? QStringLiteral("said something else than yes or no") : QStringLiteral("said no"));
    const QString why = d->leftIt ? nobodyAnswered : unanswered == Private::Instead ? QStringLiteral("the user said something else instead of yes or no. Go by that.") : "the user said no. Omargo had asked them: " + asked.title;
    d->setKeyboard(false);
    if (const QString id = std::exchange(d->cookieCall, {}); !id.isEmpty()) {
        d->setState("thinking");
        d->progress();
        if (yes)
            d->keepCookies(id, "accept");
        else
            d->reply(id, {"Not kept: " + why + (unanswered == Private::Answered ? " Ask them what they want, or go on without it." : ""), {}}, false);
        return;
    }
    if (const QString id = std::exchange(d->wantedBy, {}); !id.isEmpty()) {
        d->setState("thinking");
        d->progress();
        // Looked up again: it may not be possible any more.
        if (yes)
            d->changeOwn(id, d->own.change(d->wanted.setting, d->wanted.value));
        else
            d->reply(id, {"Not changed: " + why, {}}, false);
        return;
    }
    if (yes) {
        // Everything is looked at again: only this very step has a yes, and
        // only as long as it still is what the user saw.
        d->approved = asked.title + '\n' + asked.detail;
        d->approvedStep = d->call.next;
        --m_stepCount;
        if (d->focus.isValid())
            d->doubt = std::max(d->doubt, Private::Check);
        d->startActing();
        return;
    }
    if (d->call.instant || d->call.compact || (d->call.whole && d->said.size() == 1)) {
        if (d->call.compact)
            d->finishCompact(d->leftIt ? QStringLiteral("Not done: nobody answered in time.") : QStringLiteral("Not done: the user said no."));
        if (d->leftIt) {
            d->undone = d->said;
            for (Private::Part &part : d->undone)
                part.overheard = false;
            d->askedBack = true;
        }
        d->setAnswer(d->withMeanwhile(d->leftIt ? tr("I got no yes, so I left it.") : tr("OK, I left it.")));
        d->reading = d->leftIt || !d->meanwhile.isEmpty();
        d->end("done");
        if (!d->leftIt)
            d->away.start(d->reading ? 4000 : 1400);
        return;
    }
    d->finishSteps(why, false);
}

void Assistant::retry() {
    d->jot(DebugLog::You, QStringLiteral("had it try again"));
    d->ringedAt.reset();
    // All that was said before is what it can't take any more.
    if (m_problem.value("action") == "afresh") {
        d->forget();
        if (d->touched || !d->opened.isEmpty())
            d->remark = (d->remark + "\n(This was begun before, and a part of it is done already. See on the screen how far it got, do only what is left, and ask the user when you can't tell.)").trimmed();
    }
    if (!d->running && !d->said.isEmpty())
        d->begin(QList(d->said), d->handedOver);
}

void Assistant::repair() {
    Accessibility::repair(this, [this](const QString &error) {
        if (error.isEmpty())
            d->set(&Assistant::m_needsRepair, false, &Assistant::needsRepairChanged);
        // What was started in the meantime doesn't have to end for it.
        else if (!d->running)
            d->problem(error, {});
    });
}

void Assistant::stopAwaiting() {
    if (!d->errands.empty())
        d->jot(DebugLog::Omargo, QStringLiteral("looks out for nothing any more"));
    d->errands.clear();
    d->sayAwaited();
}

void Assistant::saysItStartedAgain() {
    d->problem(tr("The graphics card has no memory left, so Omargo started again and now draws without it. What it was doing has stopped: ask for it once more."), {});
}

void Assistant::clearMarks() {
    d->laidAside.clear();
    d->wipe();
}

void Assistant::startOver() {
    d->jot(DebugLog::You, QStringLiteral("started over"));
    d->silence();
    if (d->running)
        stop();
    d->forget();
    d->forgetLeft();
    d->ringedAt.reset();
    clearMarks();
    d->setAnswer({});
    m_progress.clear();
    d->set(&Assistant::m_request, QString(), &Assistant::requestChanged);
    if (d->base != "hidden")
        d->setState("ready");
}

void Assistant::setPanelBox(const QRect &box, const QRect &hanging) {
    d->panel = QRegion(box) + hanging;
    if (!d->strip || d->placed || box.isEmpty() || d->monitorThen.intersects(box))
        return;
    d->placed = true;
    // The windows begin to move with it.
    d->sinceMoved.start();
    if (d->oncePlaced)
        d->placing.start(0);
}

void Assistant::pointerDrawn(const QRect &monitor) {
    if (!m_pointerVisible || !monitor.contains(qFloor(m_pointer.x()), qFloor(m_pointer.y())))
        return;
    d->drawnOn = monitor;
    d->ordinary.hide();
}
