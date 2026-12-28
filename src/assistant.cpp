#include "assistant.h"

#include <QDateTime>
#include <QDeadlineTimer>
#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QRegularExpression>
#include <QUrl>

#include "accessibility.h"
#include "apps.h"
#include "binds.h"
#include "commandline.h"
#include "engine.h"
#include "eyes.h"
#include "gate.h"
#include "hands.h"
#include "history.h"
#include "hyprland.h"
#include "instant.h"
#include "labels.h"
#include "learned.h"
#include "providers.h"
#include "reader.h"
#include "settings.h"
#include "speaker.h"
#include "takeover.h"
#include "tools.h"
#include "voice.h"

namespace {

constexpr int holdToTalk = 280; // Milliseconds before a press counts as holding.
constexpr int slowAfter = 10000;
constexpr int letsGoIn = 70; // The panel gives the keyboard back to the app in a frame or two.
constexpr int mostCalls = 60; // For one request. A model that goes in circles stops here.
// Nobody says yes to a question that they can't have read or heard yet.
constexpr int readsIn = 400;
// So many times in a row was it somebody else who was being talked to.
constexpr int mostStrays = 8;

// What the AI answers when something wasn't meant for it.
const QString notForMe = QStringLiteral("[not for me]");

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

bool hasLines(const Element &element) {
    for (const char *role : {"area", "document", "multi", "paragraph", "terminal"})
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
        QString say, aside;
    } call;
    // Calls are done one at a time, and none while the user has taken over.
    struct Waiting {
        QString id, name;
        QJsonObject arguments;
        // Which look it was written for.
        int look = 0;
    };
    QList<Waiting> queue;
    bool serving = false;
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
    // The name that something was last opened by, for when that is wrong.
    QString recalled;
    QElapsedTimer sinceRecalled;
    // Whether the AI has the request yet; until then more can still join it.
    bool sent = false;
    int calls = 0;
    bool acted = false, newText = true;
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
    };
    // All of it for this task, for doing it once more.
    QList<Part> said;
    static QString textOf(const QList<Part> &parts) {
        QStringList lines;
        for (const Part &part : parts)
            lines << part.text;
        return lines.join('\n');
    }
    QElapsedTimer letGo;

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
    QString approved;
    qsizetype approvedStep = -1;
    QTimer countdown, slow, fade, away, holding, still;
    QPoint stillAt;
    int stillTries = 0;
    QRect panel;
    bool pressDown = false;
    // What it means that the shortcut is let go of, when it was only a tap.
    enum Tap { NoTap, Toggle, Listen } tap = NoTap;
    QElapsedTimer pressedFor;
    QTimer keyPause;

    // — Listening all the time —

    bool indicated = false;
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
    } earlier;
    QString heardRequest; // Shown once it is certain.
    // A spoken answer was cut off by what was said, so it has to be read now.
    bool cutOff = false;
    // The last answer was a question, to which "yes" is an answer.
    bool askedBack = false;
    // Listening ended while there was something to do, and why.
    QString deafened;
    // At a locked screen the microphone is closed until that is over.
    QTimer dozing;
    QString talkingWas;
    int strays = 0;
    qint64 askedAt = 0, spokeUntil = 0;
    QElapsedTimer sincePrepared, sinceDone;

    Private(Assistant *q, const Parts &parts) : q(q), parts(parts) {
        for (QTimer *timer : {&slow, &fade, &away, &holding, &still, &keyPause})
            timer->setSingleShot(true);
        slow.setInterval(slowAfter);
        fade.setInterval(1600);
        holding.setInterval(holdToTalk);
        still.setInterval(40);
        keyPause.setInterval(80);
        countdown.setInterval(1000);

        connect(&slow, &QTimer::timeout, this, [this] { set(&Assistant::m_slow, true, &Assistant::slowChanged); });
        connect(&fade, &QTimer::timeout, this, [this] { set(&Assistant::m_pointerVisible, false, &Assistant::pointerVisibleChanged); });
        connect(&away, &QTimer::timeout, this, [this] {
            if (!running && voicePhase.isEmpty() && !this->q->m_wantsKeyboard)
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
        connect(&keyPause, &QTimer::timeout, this, &Private::pause);
        connect(&countdown, &QTimer::timeout, this, [this] {
            QVariantMap question = this->q->m_confirmation;
            const int left = question.value("seconds").toInt() - 1;
            question["seconds"] = left;
            set(&Assistant::m_confirmation, question, &Assistant::confirmationChanged);
            if (left <= 0)
                this->q->confirm(false);
        });

        connect(parts.hands, &Hands::moved, this, [this](const QPointF &position) {
            fade.stop();
            set(&Assistant::m_pointer, position, &Assistant::pointerChanged);
            set(&Assistant::m_pointerVisible, true, &Assistant::pointerVisibleChanged);
        });
        connect(parts.hands, &Hands::pressed, q, &Assistant::pressed);

        // Hyprland reports the user's own input, wherever it goes. What goes to
        // the panel is talking to Omargo, not taking over from it.
        connect(parts.takeover, &Takeover::escape, q, &Assistant::stop);
        connect(parts.takeover, &Takeover::mouse, this, [this] {
            byHand.start();
            const auto at = this->parts.hyprland->cursor();
            if (panel.contains(at.value_or(QPoint())))
                return;
            if (following)
                pause();
            if (at && (!following || base == "paused"))
                giveBack(windowAt(*at, this->parts.hyprland->windows()).address);
        });
        connect(parts.hyprland, &Hyprland::happened, this, [this](const QString &name, const QString &data) {
            if (isNews(name))
                news.start();
            if (name == "workspacev2" || name == "focusedmonv2")
                wentElsewhere();
            // While the panel has the keyboard, a new window doesn't get it.
            if (name == "openwindow" && !following && !this->q->m_draft)
                giveBack("0x" + data.section(',', 0, 0));
        });
        connect(parts.takeover, &Takeover::key, this, [this] { userKey(true); });
        connect(parts.takeover, &Takeover::modifier, this, [this] { userKey(false); });
        connect(parts.hands, &Hands::devices, parts.takeover, &Takeover::setOwn);

        connect(parts.voice, &Voice::heard, this, &Private::heard);
        connect(parts.voice, &Voice::failed, this, &Private::heardNothing);
        connect(parts.voice, &Voice::speakingChanged, this, [this] {
            // Somebody starts talking, so there is a second or two to get ready.
            if (!this->q->m_listening || !this->parts.voice->speaking())
                return;
            // Nothing tells that the screen was locked, and nothing said there
            // is for Omargo.
            if (this->parts.hyprland->locked()) {
                dozing.start();
                QMetaObject::invokeMethod(this, [this] { this->parts.voice->cancel(); }, Qt::QueuedConnection);
                return;
            }
            if (running)
                return;
            rememberCaller();
            if (!sincePrepared.isValid() || sincePrepared.elapsed() > 30000)
                this->q->prepare();
        });
        parts.voice->setPatience([this](const QString &text) { return patience(text); });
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
        if (parts.speaker)
            connect(parts.speaker, &Speaker::speakingChanged, this, [this] {
                if (!this->parts.speaker->speaking())
                    spokeUntil = Voice::now();
                follow();
            });
        connect(parts.providers, &Providers::engineChanged, this, [this] {
            if (running)
                this->q->stop();
            engine = nullptr;
        });
        // What the user keeps out of sight from now on isn't sent along once more
        // with what was said before.
        inView = whatIsInView();
        connect(parts.settings, &Settings::changed, this, [this] {
            const QStringList now = whatIsInView();
            if (now == inView)
                return;
            inView = now;
            if (running)
                this->q->stop();
            forget();
            seen = {};
        });
    }
    QStringList inView;
    // The sound of what was said also counts, for who wants that to stay here.
    QStringList whatIsInView() const { return QStringList{parts.settings->view(), parts.settings->hearing()} + parts.settings->privateApps(); }
    // A new conversation, which begins with the instructions as they are now.
    void forget() {
        if (engine)
            engine->reset();
        instructed.clear();
    }

    template <typename Value, typename Given> void set(Value Assistant::*member, const Given &value, void (Assistant::*signal)()) {
        if (q->*member == value)
            return;
        q->*member = value;
        emit(q->*signal)();
    }

    void setState(const QString &state) {
        base = state;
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
        const QString &state = q->m_state;
        const bool working = state == "thinking" || state == "acting";
        const bool beingWritten = state == "thinking" && !unsure && q->m_stepCount == 0 && !q->m_answer.isEmpty() && !answersAloud();
        const bool shown = state != "hidden" && !(q->m_listening && !q->m_wantsKeyboard && indicated && (state == "hearing" || (working && !beingWritten)));
        set(&Assistant::m_shown, shown, &Assistant::shownChanged);
    }
    void setAnswer(const QString &text) {
        set(&Assistant::m_answer, text, &Assistant::answerChanged);
        judgeShown();
    }
    void setKeyboard(bool wanted) {
        if (wanted)
            away.stop();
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
    // What to hear of from the user's own hands.
    void follow() {
        // Escape also ends what is being said aloud.
        const bool talking = parts.speaker && parts.speaker->speaking();
        parts.takeover->watch(following                             ? Takeover::Everything
                                  : q->m_wantsKeyboard              ? Takeover::Clicks
                                  : talking || (running && !unsure) ? Takeover::ClicksAndEscape
                                  : running                         ? Takeover::Clicks
                                                                    : Takeover::Nothing);
    }

    // What the user says, whether they hold the shortcut for it or the
    // microphone just is open.
    void heard(const Voice::Said &what) {
        const bool held = !voicePhase.isEmpty();
        if (held)
            setVoicePhase({});
        // Whoever is at a locked screen may be anybody. With the shortcut held
        // down Omargo was quiet already, so that isn't its own voice.
        if (!parts.hyprland->locked() && (held || !isOwnVoice(what)) && !understood(what, held)) {
            cutOff = parts.speaker && parts.speaker->speaking();
            hush();
            take({what.text, what.sound, true, !held, what.alone});
        }
        keepListening();
    }
    void heardNothing(const QString &message) {
        if (voicePhase.isEmpty() && q->m_listening) {
            set(&Assistant::m_listening, false, &Assistant::listeningChanged);
            if (running) {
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
            problem(message, {});
        }
        keepListening();
    }
    // One thing was said with the shortcut held down, and that is over.
    void keepListening() {
        if (q->m_listening && voicePhase.isEmpty() && !dozing.isActive())
            parts.voice->start(Voice::Always, true);
    }

    // The microphone also hears Omargo, however well that is taken out.
    bool isOwnVoice(const Voice::Said &what) const {
        const Speaker *speaker = parts.speaker;
        if (!speaker || (!speaker->speaking() && what.began > spokeUntil + 300))
            return false;
        return what.text.isEmpty() || Speaker::isEcho(what.text, speaker->words());
    }
    void take(const Part &part);
    void hush() {
        if (parts.speaker)
            parts.speaker->stop();
    }
    bool answersAloud() const { return spoken && parts.speaker && parts.speaker->available() && parts.settings->speaks(); }
    void sayAloud(const QString &text) {
        if (answersAloud())
            parts.speaker->say(text);
    }

    // How long a silence means that they are done. A word that needs no more is
    // acted on at once, and somebody in the middle of a sentence gets time.
    int patience(const QString &text) const {
        if (Instant::word(text) != Instant::Word::None)
            return 350;
        if (Instant::isUnfinished(text))
            return 1800;
        const bool complete = !running && Instant::match(text, *parts.apps, parts.hyprland->windows(), parts.learned, parts.binds).isValid();
        return complete ? 450 : 800;
    }

    // A single word to Omargo itself. Returns whether that was all.
    bool understood(const Voice::Said &what, bool held) {
        const Instant::Word word = Instant::word(what.text);
        if (word == Instant::Word::Deaf) {
            hush();
            q->listen(false);
            return true;
        }
        if (word == Instant::Word::Stop && (running || !held)) {
            q->stop();
            return true;
        }
        if (running && base == "confirming")
            return answered(what, word, held);
        // Whoever is typing goes before what can be heard around them.
        if (!held && q->m_wantsKeyboard && q->m_draft)
            return true;
        // The user has the mouse, and may be talking to whoever just came in.
        // Only a word for this, or one with Omargo's name to it, gives it back.
        if (running && base == "paused") {
            if (held || what.alone) {
                if (word == Instant::Word::GoOn || word == Instant::Word::Yes)
                    q->resume();
                else if (word == Instant::Word::No)
                    q->stop();
            }
            return word != Instant::Word::None || !(held || Instant::isAddressed(what.text));
        }
        if (running && word == Instant::Word::Wait) {
            pause();
            return true;
        }
        // Held down, it is said on purpose.
        if (held)
            return false;
        // Enough of the answer it reads out.
        if (word == Instant::Word::Wait || word == Instant::Word::No)
            hush();
        if (running)
            return word == Instant::Word::Filler || word == Instant::Word::Yes || word == Instant::Word::GoOn;
        // "Yes" is an answer when there was a question, and "go on" is about
        // what was going on just now.
        const bool lately = sinceDone.isValid() && sinceDone.elapsed() < 120000;
        const bool wasAsked = lately && askedBack;
        return word != Instant::Word::None && !wasAsked && !(word == Instant::Word::GoOn && lately);
    }

    // A question is open. A yes only counts when it can be nobody but the user:
    // a page that wants something deleted could also say "yes" aloud. Paying and
    // signing in take a click or a key.
    bool answered(const Voice::Said &what, Instant::Word word, bool held) {
        const bool inTime = what.began >= askedAt + readsIn;
        if (word == Instant::Word::No) {
            q->confirm(false);
        } else if (word == Instant::Word::Yes || word == Instant::Word::GoOn) {
            if (inTime && (held || what.alone) && canBeSaid(asked))
                q->confirm(true);
            else if (inTime)
                noteOnQuestion(canBeSaid(asked) ? tr("Something else is making a sound, so click or press a key.") : tr("Click or press a key for this one."));
        } else if (what.text.isEmpty()) {
            noteOnQuestion(tr("Click or press a key for this one."));
        } else if (word == Instant::Word::None) {
            // Something else to do instead, when it is for Omargo: "no, the other
            // one". Whatever else can be heard is no answer.
            return !(held || Instant::isAddressed(what.text) || Instant::beginsWithNo(what.text));
        }
        return true;
    }
    QString howToAnswer(const Gate::Verdict &verdict) const {
        return canBeSaid(verdict) && parts.voice->writes() ? tr("Say yes or no, or click.") : tr("Click or press a key for this one.");
    }
    static bool canBeSaid(const Gate::Verdict &verdict) { return verdict.kind != "pay" && verdict.kind != "credentials"; }
    void noteOnQuestion(const QString &note) {
        QVariantMap question = q->m_confirmation;
        question["note"] = note;
        set(&Assistant::m_confirmation, question, &Assistant::confirmationChanged);
    }

    // It was for Omargo: what there was before makes way for it. When that never
    // became clear, it isn't written down as something the user asked.
    void certain(bool asked = true) {
        if (!std::exchange(unsure, false))
            return;
        strays = 0;
        for (Part &part : said)
            part.overheard = false;
        set(&Assistant::m_request, heardRequest, &Assistant::requestChanged);
        q->clearMarks();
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
        if (const QString request = std::exchange(unwritten, {}); !request.isEmpty())
            parts.history->add("request", request);
    }
    QString unwritten;
    // It was for somebody else, and is as if it was never said.
    void leaveIt() {
        unsure = stray = false;
        unwritten.clear();
        said.clear();
        doubted.clear();
        reading = earlier.reading;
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
        if (++strays < mostStrays || !q->m_listening)
            return;
        q->listen(false);
        reading = true;
        setAnswer(tr("I stopped listening, because you seemed to be talking to somebody else."));
        setState("done");
        away.start(8000);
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
            if (!q->m_wantsKeyboard && (!following || base == "paused") && byAddress(window, windows).isValid() && windows.first().address != window)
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

    // — A task —

    void begin(const QList<Part> &all, bool again = false) { begin(all, textOf(all), again); }
    void begin(const QList<Part> &all, const QString &text, bool again) {
        ++task;
        ++go;
        running = true;
        earlier = {base, q->m_request, q->m_answer, std::exchange(cutOff, false) || reading};
        said = all;
        spoken = all.last().spoken;
        stray = unsure = all.size() == 1 && all.last().overheard;
        heardRequest = text.isEmpty() ? tr("What you just said") : text;
        doubted.clear();
        unwritten.clear();
        deafened.clear();
        startOfIt.clear();
        reading = true;
        calls = 0;
        acted = false;
        newText = true;
        interjecting = held = cutShort = serving = newFront = false;
        queue.clear();
        call = {};
        approved.clear();
        doubt = Sure;
        insisted = {-1, -1};
        parts.hands->getReady();
        follow();
        // What an earlier request left on a terminal's line is still there.
        QHash<QString, QString> left;
        for (const Window &window : parts.hyprland->windows())
            if (Gate::isTerminal(window) && typed.contains(window.address))
                left.insert(window.address, typed.value(window.address));
        typed = left;
        agreed.clear();
        cookies.clear();
        lookedAround = false;
        seenAtFocus.clear();
        focus = {};
        away.stop();
        parts.hands->forgetPointer();
        q->m_stepCount = 0;
        setStep({});
        set(&Assistant::m_problem, QVariantMap(), &Assistant::problemChanged);
        // An answer that is still there keeps its own question.
        if (!unsure || q->m_answer.isEmpty())
            set(&Assistant::m_request, heardRequest, &Assistant::requestChanged);
        if (!unsure) {
            askedBack = false;
            setAnswer({});
            q->clearMarks();
            parts.history->add("request", q->m_request);
        }
        progress();
        sent = false;
        if (!again) {
            lesson.clear();
            opened.clear();
            didMore = handedOver = false;
        }

        if (parts.hyprland->locked()) {
            problem(tr("The screen is locked."), {});
            return;
        }
        if (again) {
            if (attach())
                sendRequest(remark, false);
            return;
        }
        QString remarkOnIt;
        const QString mistaken = unlearn(text, &remarkOnIt);
        const QList<Window> windows = parts.hyprland->windows();
        const Instant::Command command = Instant::match(text, *parts.apps, windows, parts.learned, parts.binds);
        if (command.isValid() && isForUs(command, all.last())) {
            certain();
            writeDown();
            recall(command.name);
            instantly(command);
            return;
        }
        if (!attach())
            return;
        if (const Instant::Command first = Instant::ahead(text, *parts.apps, windows, parts.learned); first.isValid() && isForUs(first, all.last())) {
            call.steps = first.actions;
            call.say = note = first.say;
            call.ahead = call.open = true;
            certain();
            Observation now;
            now.windows = windows;
            saw(now);
            startActing();
            return;
        }
        lesson = mistaken.isEmpty() ? Instant::named(text) : mistaken;
        sendRequest(remarkOnIt, false);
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
        if (sinceDone.isValid() && sinceDone.elapsed() < 20000)
            return true;
        // The volume is nobody's work.
        const bool presses = std::any_of(command.actions.begin(), command.actions.end(), [](const Action &action) { return action.type == Action::Key && !action.keys.value(0).startsWith("XF86"); });
        return !presses && command.own != "clear" && part.text.simplified().contains(' ');
    }

    // To the AI, with a picture of how things are now.
    void sendRequest(const QString &before, bool settle) {
        remark = before;
        handedOver = true;
        setState("thinking");
        look(looking(settle), [this, before](const Observation &observation, const QString &error) {
            if (!observation.isValid()) {
                problem(error, "retry");
                return;
            }
            saw(observation);
            const QString only = said.size() == 1 ? said.first().text : QString();
            const QString name = before.isEmpty() ? plainName(Instant::pressed(only)) : QString();
            if (const Element *button = name.isEmpty() ? nullptr : onlyOne(name, plainName(only))) {
                certain();
                Action click;
                click.type = Action::Click;
                click.element = button->id;
                call = {};
                call.steps = {click};
                call.say = tr("Pressing “%1”").arg(Labels::shown(button->name));
                note = call.say;
                call.ahead = call.whole = call.open = true;
                startWhenFree();
                return;
            }
            sent = true;
            Engine::Message message = forTheAi(said, !unsure);
            message.text += (before.isEmpty() ? QString() : '\n' + before) + "\n\n" + words();
            message.pictures = {picture()};
            engine->send(message);
        });
    }

    // The sound itself when the AI takes that: it understands far more of it
    // than this PC does, names and two languages through each other above all.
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
                lines << QStringLiteral("(The microphone is always open, so it may have been meant for somebody else, or come from a video or a call. If it clearly "
                                        "wasn't for you, %1. When it could well be for you, it is.)")
                             .arg(more ? QStringLiteral("go on as if it wasn't said")
                                       : QStringLiteral("answer with exactly %1 and call no tools").arg(notForMe));
        }
        message.text = lines.join('\n');
        return message;
    }
    bool hears() const { return parts.settings->hearing() == "ai" && parts.providers->hears(); }

    QString remark;
    bool handedOver = false;

    static QString plainName(const QString &name) {
        static const QRegularExpression after("[\\s.:…]+$");
        return name.simplified().remove(after).toCaseFolded();
    }
    // What can be pressed by that name, when nothing else has it: next to a
    // button there is often a field that is called the same. A list with gaps
    // doesn't tell.
    const Element *onlyOne(const QString &name, const QString &said) const {
        static const QSet<QString> pressable{"button", "toggle button", "link", "checkbox", "radio button", "switch", "tab", "menu item"};
        const Element *found = nullptr;
        qsizetype length = 0;
        const QString whole = said.mid(qMax<qsizetype>(0, said.indexOf(name)));
        for (const Element &element : seen.elements) {
            const QString called = plainName(element.name);
            const bool canBePressed = pressable.contains(element.role);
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
        for (const Element &element : seen.elements)
            if (found && element.id != found->id && element.role != "text" && element.role != "heading"
                && plainName(element.name) == plainName(found->name) && !element.box.contains(found->box))
                return nullptr;
        return found && found->enabled && seen.complete ? found : nullptr;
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
        // It ends up among the answer, which is Markdown.
        static const QRegularExpression marks("([\\\\`*_\\[\\]<>~|#&])");
        return tr("From now on “%1” opens %2 right away.").arg(lesson, Labels::shown(shown).replace(marks, "\\\\\\1"));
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
        // Not knowing where pictures go counts as them leaving this PC.
        if (provider.value("leavesPc", true).toBool() && !parts.settings->consented(provider.value("id").toString())) {
            if (!quietly)
                problem(tr("%1 will get pictures of your screen. Say in Settings that this is fine with you.").arg(provider.value("name").toString()), "settings");
            return false;
        }
        if (current != engine) {
            engine = current;
            instructed.clear();
            connect(current, &Engine::toolCall, this, &Private::toolCall, Qt::UniqueConnection);
            connect(current, &Engine::textDelta, this, &Private::textDelta, Qt::UniqueConnection);
            connect(current, &Engine::turnFinished, this, &Private::turnFinished, Qt::UniqueConnection);
            connect(current, &Engine::failed, this, &Private::failed, Qt::UniqueConnection);
        }
        if (const QString now = instructions(); now != instructed) {
            instructed = now;
            engine->setUp(now, Tools::definitions());
        }
        return true;
    }

    QString instructions() const {
        return Tools::instructions(parts.settings->instructions(), parts.binds ? parts.binds->listed() : QString(), parts.settings->cookies());
    }

    void end(const QString &state) {
        running = false;
        ++task;
        ++go;
        // Nobody would be watching any more.
        parts.hands->halt();
        call = {};
        queue.clear();
        parked = {};
        cookieCall.clear();
        late.clear();
        approved.clear();
        interjecting = held = cutShort = serving = false;
        countdown.stop();
        still.stop();
        keyPause.stop();
        following = false;
        sinceDone.start();
        follow();
        set(&Assistant::m_confirmation, QVariantMap(), &Assistant::confirmationChanged);
        set(&Assistant::m_clickThrough, false, &Assistant::clickThroughChanged);
        progress();
        if (q->m_pointerVisible)
            fade.start();
        setState(state);
    }

    void problem(const QString &message, const QString &action) {
        writeDown();
        certain(false);
        parts.history->add("problem", message);
        set(&Assistant::m_problem, QVariantMap{{"message", message}, {"action", action}}, &Assistant::problemChanged);
        end("problem");
        if (!q->m_listening)
            return;
        sayAloud(message);
        if (!q->m_wantsKeyboard)
            away.start(15000);
    }

    // — Looking —

    // Never at a lock screen, where there is nothing to do but guess passwords.
    bool shutOut() {
        if (!parts.hyprland->locked())
            return false;
        if (engine)
            engine->interrupt();
        problem(tr("The screen is locked."), {});
        return true;
    }
    template <typename Function> void look(const Eyes::Request &request, Function done) {
        if (!shutOut())
            parts.eyes->look(request, guarded([this, done = std::move(done)](const Observation &observation, const QString &error) {
                if (!shutOut())
                    done(observation, error);
            }));
    }

    Eyes::Request looking(bool settle = false) const {
        Eyes::Request request;
        request.view = parts.settings->view();
        request.privateApps = parts.settings->privateApps();
        request.settle = settle;
        if (!panel.isEmpty())
            request.cover << panel;
        // A model on this PC reads a smaller picture in a fraction of the time.
        if (parts.providers->current().value("kind") == "local")
            request.longest = 1280;
        return request;
    }

    void saw(const Observation &observation) {
        seen = observation;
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

    QString words() const { return Tools::describe(seen, parts.settings->privateApps()); }
    Engine::Picture picture() const { return {seen.encoded, seen.mimeType}; }

    // — What the model says —

    void textDelta(const QString &text) {
        if (!running)
            return;
        progress();
        if (!newText) {
            setAnswer(q->m_answer + text);
            return;
        }
        // Not a word of it is shown before it can't be "[not for me]" any more.
        startOfIt += text;
        const QString start = withoutTag(startOfIt);
        if (start.isEmpty() || notForMe.startsWith(start, Qt::CaseInsensitive))
            return;
        startOfIt.clear();
        newText = false;
        certain();
        setAnswer(start);
    }
    QString startOfIt;
    // One answer can be about two things that were said: "[not for me]" about
    // the first, and what the user wanted to know about the second.
    static QString withoutTag(const QString &text) {
        static const QRegularExpression space("^\\s+");
        QString rest = text;
        while (rest.remove(space).startsWith(notForMe, Qt::CaseInsensitive))
            rest.remove(0, notForMe.size());
        return rest;
    }

    void turnFinished(const QString &text) {
        if (!running)
            return;
        const QString whole = text.trimmed().isEmpty() ? startOfIt : text;
        QString answer = withoutTag(whole).trimmed();
        // Also when it was thinking aloud first, which looked like an answer.
        if (stray && calls == 0 && answer.isEmpty() && !whole.trimmed().isEmpty()) {
            leaveIt();
            return;
        }
        certain();
        writeDown();
        if (answer.isEmpty())
            answer = q->m_answer.trimmed();
        if (answer.isEmpty())
            answer = acted ? tr("Done.") : tr("The AI gave no answer.");
        parts.history->add("answer", answer);
        askedBack = answer.endsWith('?');
        if (const QString learned = learn(); !learned.isEmpty())
            answer += "\n\n" + learned;
        const QString lost = std::exchange(deafened, {});
        if (!lost.isEmpty())
            answer += "\n\n" + lost;
        setAnswer(answer);
        sayAloud(answer);
        reading = !answersAloud() || !lost.isEmpty() || Speaker::isForReading(answer);
        const bool leave = acted && q->m_marks.isEmpty();
        end("done");
        letLeave(leave);
    }
    // Out of the way again by itself once there was time to read it. With the
    // microphone open nobody comes to close it either.
    void letLeave(bool acted) {
        if ((acted || (reading && q->m_listening)) && !q->m_wantsKeyboard)
            away.start(qBound(5000, 3000 + int(q->m_answer.size()) * 60, acted ? 20000 : 60000));
    }

    void failed(Engine::Problem kind, const QString &message) {
        if (!running)
            return;
        const bool retry = kind == Engine::Problem::Unreachable || kind == Engine::Problem::Failed;
        const bool settings = !retry && kind != Engine::Problem::Refused;
        problem(message, settings ? "settings" : retry ? "retry" : "");
    }

    void toolCall(const QString &id, const QString &name, const QJsonObject &arguments) {
        if (!running)
            return;
        progress();
        certain();
        writeDown();
        newText = true;
        startOfIt.clear();
        if (++calls > mostCalls) {
            engine->interrupt();
            problem(tr("This took too many steps, so Omargo stopped."), {});
            return;
        }
        queue << Waiting{id, name, arguments, looks};
        serve();
    }

    void serve() {
        if (serving || queue.isEmpty() || base == "paused")
            return;
        serving = true;
        const Waiting next = queue.takeFirst();
        // The call before it may have changed the screen, and with it what every
        // number and position means.
        const bool old = next.look != looks;
        if (next.name == "act")
            startSteps(next.id, next.arguments, old);
        else if (next.name == "mark" && old)
            reply(next.id, {tooOld(), {}}, false);
        else if (next.name == "mark")
            mark(next.id, next.arguments);
        else if (next.name == "look")
            lookAgain(next.id, next.arguments);
        else if (next.name == "cookies")
            keepCookies(next.id, next.arguments);
        else
            reply(next.id, {QStringLiteral("There is no such tool."), {}}, false);
    }

    static QString tooOld() { return QStringLiteral("Not done: the screen is different since you wrote this. Go by the newest picture and list."); }

    void reply(const QString &id, const Engine::Message &message, bool ok) {
        serving = false;
        // What came along with it was written for a screen on which this one had
        // worked: a text meant for a field that wasn't clicked, for one.
        const QList<Waiting> others = ok ? QList<Waiting>() : std::exchange(queue, {});
        engine->answerTool(id, message, ok);
        for (const Waiting &other : others)
            engine->answerTool(other.id, {QStringLiteral("Not done: the call before it went wrong."), {}}, false);
        QTimer::singleShot(0, this, guarded([this] { serve(); }));
    }

    void mark(const QString &id, const QJsonObject &arguments) {
        QString error;
        const QList<Mark> marks = Tools::marks(arguments, seen, &error);
        QVariantList shown;
        for (const Mark &mark : marks)
            shown << QVariantMap{{"shape", mark.shape},         {"color", mark.color},       {"x", mark.box.x()},     {"y", mark.box.y()},
                                 {"width", mark.box.width()},   {"height", mark.box.height()},
                                 {"label", mark.label},         {"number", mark.number}};
        set(&Assistant::m_marks, shown, &Assistant::marksChanged);
        reply(id, {error.isEmpty() ? QStringLiteral("Drawn on the screen.") : error, {}}, error.isEmpty());
    }

    // What the user said about cookies: for every website, or for this request.
    void keepCookies(const QString &id, const QJsonObject &arguments) {
        const QString choice = arguments.value("choice").toString();
        if (!QStringList({"accept", "refuse", "ask"}).contains(choice)) {
            reply(id, {QStringLiteral("Not done: choice is accept, refuse or ask."), {}}, false);
            return;
        }
        if (!arguments.value("always").toBool()) {
            cookies = choice;
            reply(id, {QStringLiteral("Noted, for this request only."), {}}, true);
            return;
        }
        // From then on Omargo agrees to something without asking. That is for the
        // user to say, and not for an AI that may have it from a page.
        if (choice == "accept" && parts.settings->cookies() != choice && !saidToAccept()) {
            cookieCall = id;
            askedFor.clear();
            askedIn.clear();
            askUser({Gate::Ask, "agree", tr("Always accept cookies?"), tr("On every website, from now on. You can change this in Settings.")});
            return;
        }
        keepCookies(id, choice);
    }
    // In so many words, so that they needn't be asked once more.
    bool saidToAccept() const {
        static const QRegularExpression accept("\\b(accept\\w*|accepteer\\w*|agree|allow|akzept\\w*|accett\\w*|acept\\w*|aceit\\w*|toestaan|akkoord)\\b", QRegularExpression::CaseInsensitiveOption),
            always("\\b(always|every ?(time|where|site|website)|altijd|overal|elke (keer|site|website)|immer|überall|toujours|partout|siempre|sempre)\\b",
                   QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
        return std::any_of(said.begin(), said.end(), [](const Part &part) { return !part.overheard && accept.match(part.text).hasMatch() && always.match(part.text).hasMatch(); });
    }
    void keepCookies(const QString &id, const QString &choice) {
        cookies.clear();
        parts.settings->setCookies(choice);
        // It knows now, so the conversation needn't begin again for it.
        instructed = instructions();
        parts.history->add("step", choice == "accept" ? tr("Cookies: always accept") : choice == "refuse" ? tr("Cookies: always refuse") : tr("Cookies: ask each time"));
        reply(id, {QStringLiteral("Kept, for every website from now on. Go on with what you were doing, and mention in your answer that it can be changed in Settings."), {}}, true);
    }
    QString cookies;
    QString cookieCall; // Waits for the user's answer.

    void lookAgain(const QString &id, const QJsonObject &arguments) {
        Eyes::Request request = looking();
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
        look(request, [this, id, onlyInFront](const Observation &observation, const QString &error) {
            if (observation.isValid())
                saw(observation);
            answer(id, !observation.isValid() ? error : onlyInFront ? QStringLiteral("The user shows only the window in front.") : QString(),
                   observation.isValid(), observation.isValid());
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
            answer(id, told.join('\n') + (observation.isValid() ? QString() : '\n' + error), false, observation.isValid());
        });
    }

    // — Steps —

    void startSteps(const QString &id, const QJsonObject &arguments, bool old) {
        QString error;
        const QList<Action> steps = Tools::actions(arguments, seen, &error, parts.binds);
        if (old && (steps.isEmpty() || std::any_of(steps.begin(), steps.end(), [](const Action &step) {
                return step.element > 0 || step.hasPosition || step.window.startsWith("0x");
            }))) {
            reply(id, {tooOld(), {}}, false);
            return;
        }
        if (steps.isEmpty()) {
            reply(id, {error, {}}, false);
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

    // Whoever is typing to Omargo right now finishes that first.
    void startWhenFree() {
        if (interjecting || !voicePhase.isEmpty())
            held = true;
        else
            startActing();
    }

    void instantly(const Instant::Command &command) {
        if (command.own == "stop") {
            q->stop();
            return;
        }
        if (command.own == "fullscreen" || command.own == "lock" || command.own == "screenshot") {
            onTheDesktop(command);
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
            end("ready");
            q->hide();
            // Without the panel in it.
            QTimer::singleShot(150, this, [this] {
                QString error;
                if (running || parts.apps->use(Apps::TakeScreenshot, &error))
                    return;
                q->show();
                problem(error, {});
            });
            return;
        }
        setState("acting");
        setStep(command.say);
        setKeyboard(false);
        if (command.own == "lock") {
            if (parts.apps->use(Apps::LockScreen, &error))
                waitForLock(command.say, 40);
            else
                problem(error, {});
            return;
        }
        const QList<Window> windows = parts.hyprland->windows();
        const QString front = windows.value(0).address;
        if (const Gate::Verdict verdict = pointingAt(windows.value(0)); verdict.answer == Gate::Refuse) {
            parts.history->add("refused", verdict.title, windows.value(0).appClass, command.say);
            problem(verdict.title + ' ' + verdict.detail, {});
            return;
        }
        if (parts.hyprland->dispatch("hl.dsp.window.fullscreen({ mode = \"fullscreen\", window = " + Hyprland::quoted("address:" + front) + " })", &error))
            did(command.say);
        else
            problem(error, {});
    }

    // Saying that the screen is locked when it isn't is the worst thing to get
    // wrong here. Hyprland has no event for it, so this asks for a few seconds.
    void waitForLock(const QString &say, int more) {
        if (parts.hyprland->locked())
            did(say);
        else if (more == 0)
            problem(tr("The screen didn't lock. Lock it yourself before you walk away."), {});
        else
            QTimer::singleShot(100, this, guarded([this, say, more] { waitForLock(say, more - 1); }));
    }

    void did(const QString &say) {
        setAnswer(say);
        reading = false;
        end("done");
        away.start(1400);
    }

    void startActing() {
        ++go;
        acted = true;
        cutShort = false;
        q->clearMarks();
        setState("acting");
        setStep(note);
        following = true;
        setKeyboard(false);
        stillAt = parts.hyprland->cursor().value_or(stillAt);
        stillTries = 0;
        still.start(letGo.isValid() ? qMax<qint64>(25, letsGoIn - letGo.elapsed()) : 25);
    }

    // Somebody who is still moving the mouse goes first.
    void waitForStillness() {
        if (!running || !call.open)
            return;
        const QPoint now = parts.hyprland->cursor().value_or(stillAt);
        if ((now - stillAt).manhattanLength() <= 3) {
            nextStep();
            return;
        }
        stillAt = now;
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
        if (shutOut())
            return;
        const QPoint last = parts.hands->lastPosition();
        if (parts.hands->pointerKnown() && (parts.hyprland->cursor().value_or(last) - last).manhattanLength() > 40) {
            pause();
            return;
        }
        setState("acting");
        progress();
        splitLines();
        const Action action = call.steps[call.next];
        if (action.type == Action::Open && !didMore && opened.isEmpty() && returnToCaller()) {
            QTimer::singleShot(60, this, within([this] { nextStep(); }));
            return;
        }
        ++q->m_stepCount;
        setStep(note.isEmpty() || call.steps.size() > 1 ? Tools::inWords(action, seen) : note);

        const QList<Window> windows = parts.hyprland->windows();
        const Window front = !windows.isEmpty() && windows.first().onScreen ? windows.first() : Window();
        // There is no picture to compare with when nobody looked.
        if (action.usesPointer() && (action.element > 0 || action.hasPosition) && !call.instant) {
            approach(action, windows);
            return;
        }
        // A menu over the windows has the keyboard, whatever is under it.
        const bool pressing = action.type == Action::Type_ || action.type == Action::Key;
        const QString before = std::exchange(overlay, pressing ? parts.hyprland->overlay() : QString());
        if (!overlay.isEmpty() && overlay != before)
            typed.remove(overlay);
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
        if (types && doubt != Sure) {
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
        Gate::Step step;
        step.action = action;
        step.window = action.window.isEmpty() ? front : byAddress(action.window, windows);
        step.focus = pressing && !types ? Element() : focus;
        step.overlay = overlay;
        step.typed = typedAt(step.window);
        step.agreed = agreed;
        step.seen = types ? seenAtFocus : QString();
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
        if (const Element *meant = seen.element(action.element); action.type == Action::Type_ && meant && meant->editable && isElsewhere(*meant, front)) {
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
        if (!button.isValid() || std::none_of(seen.elements.begin(), seen.elements.end(), same))
            return {};
        QStringList words;
        for (const Element &element : seen.elements)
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
        parts.eyes->inspect(seen, step.focus.box.center(), step.focus, step.window, panel.isEmpty() ? QList<QRect>() : QList<QRect>{panel},
                            within([this](const Eyes::Inspection &found) {
            parts.reader->readDialog(found.dialog, within([this](const QString &words) {
                seenAtFocus = (wordsAround(focus) + '\n' + words).trimmed();
                lookedAround = true;
                nextStep();
            }));
        }));
    }

    // Between the lines of a form the keyboard goes somewhere else, so there it
    // is one line at a time. In a document it is just text.
    void splitLines() {
        Action &action = call.steps[call.next];
        const qsizetype enter = action.text.indexOf('\n');
        if (action.type != Action::Type_ || enter < 0 || enter + 1 >= action.text.size() || Gate::isTerminal(keyboard)
            || (focus.isValid() ? hasLines(focus) : action.text.count('\n') > 2))
            return;
        Action rest = action;
        rest.text = action.text.mid(enter + 1);
        rest.element = 0;
        action.text.truncate(enter + 1);
        call.steps.insert(call.next + 1, rest);
    }

    void findFocus(const Window &window) {
        parts.eyes->focused(window, within([this](const Element &element) {
            if (!element.isValid() && doubt == Lost && !Gate::isTerminal(keyboard)) {
                finishSteps(QStringLiteral("this app doesn't say which field has the keyboard now. Click the field you mean, and then type."), false);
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
        }));
    }

    // To the target, and meanwhile a close look at what is there now: the
    // screen may have changed since the model saw it.
    void approach(const Action &action, const QList<Window> &windows) {
        const Element *meant = seen.element(action.element);
        const QPoint point = meant ? meant->box.center() : action.position.toPoint();
        const auto changed = [&](const QPoint &at) {
            const Window now = windowAt(at, windows), then = windowAt(at, seen.windows);
            return !now.isSame(then) || now.geometry != then.geometry;
        };
        const Window now = windowAt(point, windows);
        const bool drags = action.type == Action::Drag;
        if (changed(point) || (drags && changed(action.end.toPoint()))) {
            finishSteps(QStringLiteral("the windows there changed since the picture was taken."), false);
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
        // What is off limits isn't read or pointed at either.
        if (pointingAt(now).answer == Gate::Refuse) {
            Gate::Step there;
            there.window = now;
            there.action = action;
            judge(there, point, end);
            return;
        }
        parts.eyes->inspect(seen, point, meant ? *meant : Element(), now, panel.isEmpty() ? QList<QRect>() : QList<QRect>{panel},
                            within([this, action, point, now, end, windows, meant = meant ? *meant : Element()](const Eyes::Inspection &found) {
            QPoint place = point;
            if (found.element.isValid() && meant.isValid())
                place = found.element.box.center();
            if (place != point && !windowAt(place, windows).isSame(now)) {
                finishSteps(QStringLiteral("it moved behind another window."), false);
                return;
            }
            if (found.element.isValid() && meant.isValid())
                ;
            else if (!found.same && (place != insisted || found.crop.isNull())) {
                // The second time it asks for the same spot it gets it: some
                // things, such as a video, never look the same twice.
                insisted = place;
                finishSteps(QStringLiteral("it looks different there now."), false);
                return;
            }
            Gate::Step step;
            step.action = action;
            step.window = now;
            step.element = found.element.isValid() ? found.element : meant;
            step.focus = focus;
            const bool presses = action.type != Action::Hover && action.type != Action::Scroll;
            const bool context = Gate::needsContext(step), named = found.element.isValid() && !found.element.name.isEmpty();
            const QString around = context ? wordsAround(meant) : QString();
            step.seen = around;
            if (!presses || (named && (!context || saysEnough(around))) || !parts.reader->available()) {
                judge(step, place, end);
                return;
            }
            // Nothing but the model says what is there, so the words are read
            // from the picture. The pointer is on its way meanwhile.
            auto both = std::make_shared<int>(2);
            auto words = std::make_shared<QString>();
            const auto go = within([this, both, words, step, place, end] {
                if (--*both > 0)
                    return;
                Gate::Step complete = step;
                complete.seen = *words;
                judge(complete, place, end);
            });
            const auto know = [words, go, around](const QString &read) {
                *words = (around + '\n' + read).trimmed();
                go();
            };
            if (context)
                parts.reader->readDialog(found.dialog, know);
            else
                parts.reader->read(found.crop, know);
            Action hover;
            hover.type = Action::Hover;
            perform(hover, place, {}, go);
        }));
    }
    QPoint insisted{-1, -1};

    // The strictest of what there is to say about it. A drag also touches the
    // window it ends in, and one that ends on the same button is a click.
    // The least there is to do with a window: whether Omargo may at all.
    Gate::Verdict pointingAt(const Window &window) const {
        Gate::Step step;
        step.window = window;
        step.action.type = Action::Hover;
        return window.isValid() ? verdictOn(step, window) : Gate::Verdict();
    }

    Gate::Verdict verdictOn(const Gate::Step &step, const Window &end) const {
        const Gate::Rules rules{parts.settings->confirm(), parts.settings->privateApps(), cookies.isEmpty() ? parts.settings->cookies() : cookies};
        Gate::Verdict verdict = Gate::judge(step, rules);
        if (step.action.type != Action::Drag)
            return verdict;
        const auto also = [&](const Gate::Step &other) {
            const Gate::Verdict more = Gate::judge(other, rules);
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
            told += QStringLiteral(" There may be something on the line already: press Ctrl+C first.");
        return told;
    }

    void judge(const Gate::Step &step, std::optional<QPoint> place, const Window &end = {}) {
        const Gate::Verdict verdict = verdictOn(step, end);
        const QString what = verdict.title + '\n' + verdict.detail;
        if (verdict.answer == Gate::Refuse) {
            // Not the detail: that may quote what was going to be typed.
            parts.history->add("refused", verdict.title, step.window.appClass, Tools::inWords(step.action, seen));
            if (call.instant)
                problem(verdict.detail.isEmpty() ? verdict.title : verdict.title + ' ' + verdict.detail, {});
            else
                finishSteps(forTheModel(verdict, step), false);
            return;
        }
        if (verdict.answer == Gate::Ask && (approved != what || approvedStep != call.next)) {
            askedFor = Tools::inWords(step.action, seen);
            askedIn = step.window.appClass;
            askUser(verdict);
            return;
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

    void askUser(const Gate::Verdict &question) {
        asked = question;
        set(&Assistant::m_confirmation,
            QVariantMap{{"title", question.title}, {"detail", question.detail}, {"kind", question.kind}, {"seconds", parts.answerWithin}},
            &Assistant::confirmationChanged);
        slow.stop();
        countdown.start();
        askedAt = Voice::now();
        if (q->m_listening)
            noteOnQuestion(howToAnswer(question));
        sayAloud(question.title);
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
            QTimer::singleShot(action.amount, this, finished);
            return;
        case Action::Open:
            if (!open(action.text, &error)) {
                finishSteps(error, false);
                return;
            }
            parts.hands->forgetPointer();
            if (call.instant)
                finished();
            else
                afterWindowOpens(!Apps::isPlace(action.text), finished);
            return;
        case Action::Focus:
        case Action::MoveWindow:
        case Action::CloseWindow: {
            const QString command = action.window.startsWith("workspace:") ? Hyprland::toWorkspace(action.window.mid(10))
                : action.type == Action::MoveWindow ? Hyprland::moveWindow(action.window, action.text)
                : QString(action.type == Action::Focus ? "hl.dsp.focus({ window = %1 })" : "hl.dsp.window.close({ window = %1 })")
                      .arg(Hyprland::quoted("address:" + action.window));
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
        const QPoint pointer = parts.hyprland->cursor().value_or(QPoint());
        if (action.type == Action::Scroll && !where && step.window.isValid()) {
            const QList<Window> windows = parts.hyprland->windows();
            if (!windowAt(pointer, windows).isSame(step.window) || panel.contains(pointer))
                where = step.window.geometry.center();
            if (where && !windowAt(*where, windows).isSame(step.window)) {
                finishSteps(QStringLiteral("another window lies over it."), false);
                return;
            }
        }
        doingIn = step.window;
        if (action.type == Action::Shortcut) {
            const Binds::Bind *bind = parts.binds ? parts.binds->find(action.text) : nullptr;
            // What it sets off may show before the keys are up again.
            news.invalidate();
            perform(exact, where, action.end, within([this, finished, most = bind && bind->starts ? 1500 : 150] {
                parts.hands->forgetPointer();
                if (news.isValid())
                    QTimer::singleShot(qMax<qint64>(0, 180 - news.elapsed()), this, finished);
                else
                    afterWindowOpens(false, finished, most);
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
        const QRect near = panel.adjusted(-8, -8, 8, 8);
        const bool under = !panel.isEmpty() && place && (near.contains(*place) || (action.type == Action::Drag && near.contains(end.toPoint())));
        const auto go = within([this, step, done] {
            doing = step.action.type;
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
                else
                    pause();
            }, Qt::SingleShotConnection);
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
        *error = tr("There is no app called “%1”.").arg(target.left(60));
        return false;
    }

    // An app takes a moment to show its window, or never does. A page or a file
    // may also open in the window that is in front already, which says so.
    void afterWindowOpens(bool inOneOfItsOwn, std::function<void()> then, int most = 4000) {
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
        connect(parts.hyprland, &Hyprland::happened, wait, [limit, front, last, any = most < 4000](const QString &name, const QString &data) {
            // The window is there; its contents need a moment more.
            if (name == "openwindow" || (name == "activewindowv2" && data != front) || (any && isNews(name)))
                limit->start(int(qMin<qint64>(180, last.remainingTime())));
        });
        limit->start(most);
    }

    void stepDone(const Gate::Step &step) {
        const Action &action = step.action;
        parts.history->add("step", Tools::inWords(action, seen), step.window.appClass);
        call.done << Tools::report(action);
        ++call.next;
        if (action.type == Action::Open)
            opened << action.text;
        else if (action.type != Action::Wait)
            didMore = true;
        keepTrack(step);
        progress();
        // What the step sets off has to begin before the next one lands in it.
        const int pause = action.type == Action::Type_ ? 15 : action.type == Action::Hover || action.type == Action::Scroll ? 60 : 90;
        QTimer::singleShot(call.next < call.steps.size() ? pause : 0, this, within([this] { nextStep(); }));
    }

    // Follows what has the keyboard and what is typed there, for the Gate.
    void keepTrack(const Gate::Step &step) {
        const Action &action = step.action;
        if (!step.overlay.isEmpty()) {
            typed[step.overlay] = Gate::typedAfter(typed.value(step.overlay), action);
        } else if (action.type == Action::Shortcut) {
            // Another window may be in front now. If it is one that was there
            // before, the AI looks first.
            newFront = true;
            doubt = std::max(doubt, Check);
        } else if (action.type == Action::Type_ || action.type == Action::Key) {
            typed[step.window.address] = Gate::typedAfter(typedAt(step.window), action);
            if (nodded)
                agreed = typedAt(step.window);
            lookedAround = false;
            if (!Gate::isTerminal(step.window))
                doubt = std::max(doubt, movesFocus(action));
        } else if (action.usesPointer() && action.type != Action::Hover && action.type != Action::Scroll) {
            keyboard = step.window;
            focus = step.element;
            seenAtFocus = step.seen;
            lookedAround = false;
            // Only a field is sure to take the keyboard itself.
            doubt = step.element.editable || Gate::isTerminal(step.window) ? Sure : Check;
            clicked.start();
            newFront = false;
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

    // What an action does to where the keyboard is, as far as anybody can tell.
    Doubt movesFocus(const Action &action) const {
        if (action.type == Action::Type_)
            return action.text.contains('\n') && !hasLines(focus) ? Lost : focus.isValid() && !focus.editable ? Check : Sure;
        const QString key = action.keys.last();
        const QStringList with = action.keys.mid(0, action.keys.size() - 1);
        if (with.isEmpty() || with == QStringList{"shift"}) {
            if ((key == "Return" || key == "KP_Enter") && hasLines(focus))
                return Sure;
            if (QStringList{"Tab", "ISO_Left_Tab", "Return", "KP_Enter", "Escape"}.contains(key))
                return Lost;
            // In a field, letters and arrows stay in the field.
            return focus.isValid() && focus.editable && !key.startsWith('F') ? Sure : Check;
        }
        return Check;
    }
    // Somebody or something was at the line of this terminal.
    void lineChanged(const Window &window) {
        if (!Gate::isTerminal(window))
            return;
        Action change;
        change.type = Action::Key;
        change.keys = QStringList{"Up"};
        typed[window.address] = Gate::typedAfter(typedAt(window), change);
    }
    QString typedAt(const Window &window) const { return typed.value(overlay.isEmpty() ? window.address : overlay); }

    // Ends the call, all done or stopped at the step where it went wrong.
    void finishSteps(const QString &wrong, bool ok) {
        const Call finished = call;
        ++go;
        call.open = false;
        held = cutShort = false;
        approved.clear();
        if (finished.whole && ok) {
            did(finished.say);
            return;
        }
        if (finished.ahead) {
            call = {};
            sendRequest(ok ? QStringLiteral("(Omargo has already done this part itself: %1. The picture is from after that.)").arg(finished.say)
                           : QStringLiteral("(%1: not done, because %2)").arg(finished.say, wrong), true);
            return;
        }
        if (finished.instant) {
            if (!ok) {
                problem(wrong, {});
                return;
            }
            did(finished.say);
            return;
        }
        QStringList told;
        for (qsizetype i = 0; i < finished.done.size(); ++i)
            told << QStringLiteral("%1. %2: done").arg(i + 1).arg(finished.done[i]);
        if (!ok && finished.next < finished.steps.size()) {
            told << QStringLiteral("%1. %2: not done, because %3").arg(finished.next + 1).arg(Tools::report(finished.steps[finished.next]), wrong);
            if (finished.next + 1 < finished.steps.size())
                told << QStringLiteral("The steps after it weren't done either.");
        }
        if (!finished.say.isEmpty())
            told << "The rest of the call wasn't understood. " + finished.say;
        if (!finished.aside.isEmpty())
            told << finished.aside;
        const bool all = ok && finished.say.isEmpty();
        setState("thinking");
        look(looking(!finished.done.isEmpty()), [this, id = finished.id, told, all](const Observation &observation, const QString &error) {
            QStringList lines = told;
            if (observation.isValid()) {
                saw(observation);
                insisted = all ? QPoint(-1, -1) : insisted;
                if (!observation.changed)
                    lines << QStringLiteral("Nothing on the screen looks different from before.");
            } else {
                lines << "There is no new picture: " + error;
            }
            answer(id, lines.join('\n'), all, observation.isValid());
        });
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
        keepListening();
    }

    // — The user takes over —

    void userKey(bool types) {
        byHand.start();
        // Talking to Omargo isn't taking over from it.
        if (q->m_wantsKeyboard || pressDown)
            return;
        // With the user holding Ctrl, what is being typed now would be shortcuts.
        if (parts.hands->busy())
            pause();
        // A moment later, since it may turn out to be Omargo's own shortcut.
        else if (types || base == "acting")
            keyPause.start();
    }

    void pause() {
        keyPause.stop();
        if (!running || (base != "acting" && base != "thinking"))
            return;
        ++go;
        held = cutShort = false;
        approved.clear();
        set(&Assistant::m_clickThrough, false, &Assistant::clickThroughChanged);
        parts.hands->halt();
        still.stop();
        slow.stop();
        parts.history->add("stopped", tr("You took over"));
        setState("paused");
    }

    // Stops halfway a step, until the user is done with the panel.
    void hold() {
        cutShort = parts.hands->busy() && (doing == Action::Type_ || doing == Action::Key);
        held = true;
        ++go;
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
        // another app has it.
        if (canTalk && (!m_listening || d->parts.voice->obstacle() == "taken"))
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
    if (!d->running) {
        d->rememberCaller();
        if (!d->caller.monitor.isEmpty())
            d->set(&Assistant::m_screen, d->caller.monitor, &Assistant::screenChanged);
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
    // Next time starts with an empty field, not with an old problem.
    d->away.stop();
    d->setAnswer({});
    d->set(&Assistant::m_request, QString(), &Assistant::requestChanged);
    d->setState("hidden");
}

void Assistant::ask(const QString &text) {
    if (const QString request = text.trimmed(); !request.isEmpty())
        d->take({request});
}

void Assistant::Private::take(const Part &part) {
    const QString &request = part.text;
    if (!running) {
        // Someone who talks goes on with what they were doing.
        if (part.overheard)
            rememberCaller();
        else if (base == "hidden")
            q->show();
        begin({part});
        return;
    }
    // More to go on for the task that is running. It may just be a stop.
    const Instant::Command command = Instant::match(request, *parts.apps, {});
    if (command.own == "stop") {
        q->stop();
        return;
    }
    // Said into the room, and not to Omargo by name.
    const bool aside = part.overheard && base != "confirming" && !Instant::isAddressed(request);
    // No AI hears of what is added to these.
    if (call.instant || call.whole) {
        if (aside && !part.alone)
            return;
        static const QRegularExpression no("^\\W*(no|nope|nee|never ?mind|forget it|laat maar|toch niet|niet doen)([\\s,]+(thanks|thank you|bedankt|dank je|dank je wel))?\\W*$",
                                           QRegularExpression::CaseInsensitiveOption);
        const QList<Part> all = said + QList<Part>{part};
        if (no.match(request).hasMatch()) {
            if (base == "confirming")
                q->confirm(false);
            else
                q->stop();
            return;
        }
        end("ready");
        begin(all);
        return;
    }
    // What it turns out to be about isn't in the first words any more.
    lesson.clear();
    if (aside) {
        // The AI hears of it, and the rest goes on as it was: it may be about
        // this, and it may be about dinner.
        said << part;
        if (engine && sent)
            engine->steer(forTheAi({part}, !unsure));
        return;
    }
    certain();
    writeDown();
    stray = false;
    parts.history->add("request", request);
    spoken = part.spoken;
    said << part;
    said.last().overheard = false;
    if (!request.isEmpty())
        set(&Assistant::m_request, request, &Assistant::requestChanged);
    if (engine && sent)
        engine->steer(forTheAi({part}, true));
    setKeyboard(false);
    if (base == "confirming")
        q->confirm(false);
    else if (base == "paused")
        q->resume();
    else
        release();
}

void Assistant::listen(bool on) {
    if (on == m_listening)
        return;
    d->silence();
    d->dozing.stop();
    d->deafened.clear();
    if (!on) {
        d->set(&Assistant::m_listening, false, &Assistant::listeningChanged);
        d->parts.voice->cancel();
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
    d->strays = 0;
    if (!d->running)
        d->rememberCaller();
    if (!d->caller.monitor.isEmpty())
        d->set(&Assistant::m_screen, d->caller.monitor, &Assistant::screenChanged);
    d->set(&Assistant::m_listening, true, &Assistant::listeningChanged);
    if (!d->running && d->base != "done" && !m_draft)
        hide();
    else
        d->setKeyboard(d->running ? m_wantsKeyboard : false);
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
    d->engine->warmUp();
    d->parts.hands->getReady();
    // The first look at an app's controls is the slow one; have it over with.
    d->parts.eyes->look(d->looking(), [](const Observation &, const QString &) {});
}

void Assistant::startListening() {
    // Also stops what is being typed, as the shortcut does.
    if (!m_wantsKeyboard)
        show();
    if (!d->parts.voice->available()) {
        if (!d->running)
            d->problem(d->parts.voice->missing(), {});
        return;
    }
    d->hush();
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
    d->parts.hands->halt();
    d->parts.eyes->cancel();
    d->hush();
    d->silence();
    if (!d->running)
        return;
    if (d->engine)
        d->engine->interrupt();
    d->writeDown();
    if (!d->unsure)
        d->parts.history->add("stopped", m_request);
    d->certain(false);
    const QString lost = std::exchange(d->deafened, {});
    d->setAnswer(lost.isEmpty() ? tr("Stopped.") : tr("Stopped.") + "\n\n" + lost);
    d->reading = !lost.isEmpty();
    d->end("done");
    if (!m_wantsKeyboard)
        d->away.start(4000);
}

void Assistant::resume() {
    if (!d->running || d->base != "paused")
        return;
    d->interjecting = d->held = false;
    d->rememberCaller();
    d->parts.hands->forgetPointer();
    // The user may have gone to another field.
    d->doubt = std::max(d->doubt, Private::Check);
    d->setKeyboard(false);
    d->setState("thinking");
    d->progress();
    // Whatever the user did to the line of a terminal, it isn't known now.
    if (const QList<Window> windows = d->parts.hyprland->windows(); !windows.isEmpty())
        d->lineChanged(windows.first());
    const QString why = "The user took over the mouse or keyboard for a moment and has now said to go on. Look at the screen as it is now "
                        "and do what is left.";
    QString id = d->call.open ? d->call.id : QString();
    if (d->call.instant) {
        d->startActing();
        return;
    }
    if (d->call.ahead) {
        d->call = {};
        d->sendRequest('(' + why + ')', false);
        return;
    }
    QStringList told;
    for (const QString &step : std::as_const(d->call.done))
        told << step + ": done";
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
        d->engine->answerTool(other.id, {QStringLiteral("Not done: the user took over in the meantime."), {}}, false);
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
    // Whoever had opened the panel to say something has answered this instead.
    d->interjecting = false;
    const Gate::Verdict asked = d->asked;
    d->set(&Assistant::m_confirmation, QVariantMap(), &Assistant::confirmationChanged);
    d->parts.history->add(yes ? "confirmed" : "declined", asked.title, d->askedIn, d->askedFor);
    d->setKeyboard(false);
    if (const QString id = std::exchange(d->cookieCall, {}); !id.isEmpty()) {
        d->setState("thinking");
        d->progress();
        if (yes)
            d->keepCookies(id, "accept");
        else
            d->reply(id, {QStringLiteral("Not kept: the user said no. Ask them what they want, or go on without it."), {}}, false);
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
    if (d->call.instant || (d->call.whole && d->said.size() == 1)) {
        d->setAnswer(tr("Not done."));
        d->reading = false;
        d->end("done");
        d->away.start(1400);
        return;
    }
    d->finishSteps(QStringLiteral("the user said no."), false);
}

void Assistant::retry() {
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

void Assistant::clearMarks() { d->set(&Assistant::m_marks, QVariantList(), &Assistant::marksChanged); }

void Assistant::startOver() {
    d->silence();
    if (d->running)
        stop();
    d->forget();
    clearMarks();
    d->setAnswer({});
    d->set(&Assistant::m_request, QString(), &Assistant::requestChanged);
    if (d->base != "hidden")
        d->setState("ready");
}

void Assistant::setPanelBox(const QRect &box) { d->panel = box; }
