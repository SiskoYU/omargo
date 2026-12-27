#include "assistant.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QRegularExpression>
#include <QUrl>

#include "accessibility.h"
#include "apps.h"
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
#include "takeover.h"
#include "tools.h"
#include "voice.h"

namespace {

constexpr int holdToTalk = 280; // Milliseconds before a press counts as holding.
constexpr int slowAfter = 10000;
constexpr int letsGoIn = 70; // The panel gives the keyboard back to the app in a frame or two.
constexpr int mostCalls = 60; // For one request. A model that goes in circles stops here.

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

    // The tool call being carried out.
    struct Call {
        QString id;
        QList<Action> steps;
        qsizetype next = 0;
        QStringList done;
        bool open = false;
        bool instant = false;
        // The part of a request that didn't have to wait for the AI.
        bool ahead = false;
        QString say, aside;
    } call;
    // Calls are done one at a time, and none while the user has taken over.
    struct Waiting {
        QString id, name;
        QJsonObject arguments;
    };
    QList<Waiting> queue;
    bool serving = false;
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
    // Everything the user said for this task, for doing it once more.
    QStringList said;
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
    QString agreed; // As Gate::Step has it.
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
    bool shownByPress = false, pressDown = false;
    QTimer keyPause;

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
        connect(&holding, &QTimer::timeout, this, [this] { this->q->startListening(); });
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
            const auto at = this->parts.hyprland->cursor();
            if (panel.contains(at.value_or(QPoint())))
                return;
            if (following)
                pause();
            else if (at)
                giveBack(windowAt(*at, this->parts.hyprland->windows()).address);
        });
        connect(parts.hyprland, &Hyprland::happened, this, [this](const QString &name, const QString &data) {
            // While the panel has the keyboard, a new window doesn't get it.
            if (name == "openwindow" && !following && !this->q->m_draft)
                giveBack("0x" + data.section(',', 0, 0));
        });
        connect(parts.takeover, &Takeover::key, this, [this] { userKey(true); });
        connect(parts.takeover, &Takeover::modifier, this, [this] { userKey(false); });
        connect(parts.hands, &Hands::devices, parts.takeover, &Takeover::setOwn);

        connect(parts.voice, &Voice::heard, this, [this](const QString &text) {
            setVoicePhase({});
            this->q->ask(text);
        });
        connect(parts.voice, &Voice::failed, this, [this](const QString &message) {
            setVoicePhase({});
            if (running) {
                setKeyboard(false);
                release();
            } else {
                problem(message, {});
            }
        });
        connect(parts.providers, &Providers::engineChanged, this, [this] {
            if (running)
                this->q->stop();
            engine = nullptr;
        });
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
    void publish() {
        // busy goes with the state's signal, so it is sent for either.
        const QString state = voicePhase.isEmpty() ? base : voicePhase;
        q->m_state = state;
        emit q->stateChanged();
    }
    void setAnswer(const QString &text) { set(&Assistant::m_answer, text, &Assistant::answerChanged); }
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
    }
    // What to hear of from the user's own hands.
    void follow() { parts.takeover->watch(following ? Takeover::Everything : q->m_wantsKeyboard ? Takeover::Clicks : Takeover::Nothing); }

    // The user went on with something else, next to an answer or while the AI
    // thinks: the keyboard goes along.
    void giveBack(const QString &window) {
        if (!q->m_wantsKeyboard || !voicePhase.isEmpty() || pressDown)
            return;
        if (base == "ready" && !q->m_draft)
            q->hide();
        else
            setKeyboard(false);
        QTimer::singleShot(letsGoIn, this, [this, window] {
            const QList<Window> windows = parts.hyprland->windows();
            if (!q->m_wantsKeyboard && !following && byAddress(window, windows).isValid() && windows.first().address != window)
                parts.hyprland->focusInPlace(window);
        });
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

    void begin(const QString &text, bool again = false) {
        ++task;
        ++go;
        running = true;
        said = {text};
        calls = 0;
        acted = false;
        newText = true;
        interjecting = held = cutShort = serving = newFront = false;
        queue.clear();
        call = {};
        approved.clear();
        doubt = Sure;
        parts.hands->getReady();
        // What an earlier request left on a terminal's line is still there.
        QHash<QString, QString> left;
        for (const Window &window : parts.hyprland->windows())
            if (Gate::isTerminal(window) && typed.contains(window.address))
                left.insert(window.address, typed.value(window.address));
        typed = left;
        agreed.clear();
        lookedAround = false;
        seenAtFocus.clear();
        focus = {};
        away.stop();
        parts.hands->forgetPointer();
        q->m_stepCount = 0;
        setStep({});
        setAnswer({});
        set(&Assistant::m_problem, QVariantMap(), &Assistant::problemChanged);
        set(&Assistant::m_request, text, &Assistant::requestChanged);
        q->clearMarks();
        parts.history->add("request", text);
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
        const Instant::Command command = Instant::match(text, *parts.apps, windows, parts.learned);
        if (command.isValid()) {
            recall(command.name);
            instantly(command);
            return;
        }
        if (!attach())
            return;
        if (const Instant::Command first = Instant::ahead(text, *parts.apps, windows, parts.learned); first.isValid()) {
            call.steps = first.actions;
            call.say = note = first.say;
            call.ahead = call.open = true;
            saw({});
            startActing();
            return;
        }
        lesson = mistaken.isEmpty() ? Instant::named(text) : mistaken;
        sendRequest(remarkOnIt, false);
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
            sent = true;
            engine->send({said.join('\n') + (before.isEmpty() ? QString() : '\n' + before) + "\n\n" + words(), {picture()}});
        });
    }

    QString remark;
    bool handedOver = false;

    void recall(const QString &name) {
        recalled = name;
        sinceRecalled.start();
    }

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
        } else if (what.startsWith('/') || what.startsWith("~/")) {
            what = QDir::cleanPath(what.startsWith('~') ? QDir::homePath() + what.mid(1) : what);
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

    // The engine for the AI in use, told what it is and can do.
    bool attach() {
        const QVariantMap provider = parts.providers->current();
        QString why;
        Engine *current = parts.providers->engine(&why);
        if (!current) {
            problem(why.isEmpty() ? tr("Choose the AI that Omargo works with first.") : why, "settings");
            return false;
        }
        // Not knowing where pictures go counts as them leaving this PC.
        if (provider.value("leavesPc", true).toBool() && !parts.settings->consented(provider.value("id").toString())) {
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
        const QString instructions = Tools::instructions(parts.settings->instructions());
        if (instructions != instructed) {
            instructed = instructions;
            engine->setUp(instructions, Tools::definitions());
        }
        return true;
    }

    void end(const QString &state) {
        running = false;
        ++task;
        ++go;
        // Nobody would be watching any more.
        parts.hands->halt();
        call = {};
        queue.clear();
        approved.clear();
        interjecting = held = cutShort = serving = false;
        countdown.stop();
        still.stop();
        keyPause.stop();
        following = false;
        follow();
        set(&Assistant::m_confirmation, QVariantMap(), &Assistant::confirmationChanged);
        set(&Assistant::m_clickThrough, false, &Assistant::clickThroughChanged);
        progress();
        if (q->m_pointerVisible)
            fade.start();
        setState(state);
    }

    void problem(const QString &message, const QString &action) {
        parts.history->add("problem", message);
        set(&Assistant::m_problem, QVariantMap{{"message", message}, {"action", action}}, &Assistant::problemChanged);
        end("problem");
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
            parts.eyes->look(request, guarded(std::move(done)));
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
        setAnswer(newText ? text : q->m_answer + text);
        newText = false;
    }

    void turnFinished(const QString &text) {
        if (!running)
            return;
        QString answer = text.trimmed().isEmpty() ? q->m_answer.trimmed() : text.trimmed();
        if (answer.isEmpty())
            answer = acted ? tr("Done.") : tr("The AI gave no answer.");
        parts.history->add("answer", answer);
        if (const QString learned = learn(); !learned.isEmpty())
            answer += "\n\n" + learned;
        setAnswer(answer);
        const bool leave = acted && q->m_marks.isEmpty();
        end("done");
        // Out of the way again by itself once there was time to read it.
        if (leave && !q->m_wantsKeyboard)
            away.start(qBound(5000, 3000 + int(answer.size()) * 60, 20000));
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
        newText = true;
        if (++calls > mostCalls) {
            engine->interrupt();
            problem(tr("This took too many steps, so Omargo stopped."), {});
            return;
        }
        queue << Waiting{id, name, arguments};
        serve();
    }

    void serve() {
        if (serving || queue.isEmpty() || base == "paused")
            return;
        serving = true;
        const Waiting next = queue.takeFirst();
        if (next.name == "act")
            startSteps(next.id, next.arguments);
        else if (next.name == "mark")
            mark(next.id, next.arguments);
        else if (next.name == "look")
            lookAgain(next.id, next.arguments);
        else
            reply(next.id, {QStringLiteral("There is no such tool."), {}}, false);
    }

    void reply(const QString &id, const Engine::Message &message, bool ok) {
        serving = false;
        engine->answerTool(id, message, ok);
        QTimer::singleShot(0, this, guarded([this] { serve(); }));
    }

    void mark(const QString &id, const QJsonObject &arguments) {
        QString error;
        const QList<Mark> marks = Tools::marks(arguments, seen, &error);
        QVariantList shown;
        for (const Mark &mark : marks)
            shown << QVariantMap{{"shape", mark.shape},         {"x", mark.box.x()},     {"y", mark.box.y()},
                                 {"width", mark.box.width()},   {"height", mark.box.height()},
                                 {"label", mark.label},         {"number", mark.number}};
        set(&Assistant::m_marks, shown, &Assistant::marksChanged);
        reply(id, {error.isEmpty() ? QStringLiteral("Drawn on the screen.") : error, {}}, error.isEmpty());
    }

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
                   observation.isValid());
        });
    }

    Monitor monitorAt(const QPoint &point) const {
        for (const Monitor &monitor : seen.monitors)
            if (monitor.geometry.contains(point))
                return monitor;
        return {};
    }

    // Tells the model how it went, with the screen as it is now.
    void answer(const QString &id, const QString &outcome, bool ok) {
        call = {};
        // The user may have taken over while this was being looked at.
        if (base != "paused") {
            setState("thinking");
            progress();
        }
        const QString text = outcome.isEmpty() ? words() : outcome + "\n\n" + words();
        reply(id, {text, {picture()}}, ok);
    }

    // — Steps —

    void startSteps(const QString &id, const QJsonObject &arguments) {
        QString error;
        const QList<Action> steps = Tools::actions(arguments, seen, &error);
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
        // Whoever is typing to Omargo right now finishes that first.
        if (interjecting || !voicePhase.isEmpty())
            held = true;
        else
            startActing();
    }
    QString note;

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
        if (command.own == "lock") {
            if (parts.apps->use(Apps::LockScreen, &error))
                waitForLock(command.say, 40);
            else
                problem(error, {});
            return;
        }
        const QList<Window> windows = parts.hyprland->windows();
        const QString front = windows.value(0).address;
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
        ++q->m_stepCount;
        setStep(note.isEmpty() || call.steps.size() > 1 ? Tools::inWords(action, seen) : note);

        const QList<Window> windows = parts.hyprland->windows();
        const Window front = !windows.isEmpty() && windows.first().onScreen ? windows.first() : Window();
        // There is no picture to compare with when nobody looked.
        if (action.usesPointer() && (action.element > 0 || action.hasPosition) && !call.instant) {
            approach(action, windows);
            return;
        }
        const bool types = action.type == Action::Type_ || action.type == Action::Key;
        if (types && newFront) {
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
        step.focus = focus;
        step.typed = typedAt(step.window);
        step.agreed = agreed;
        step.seen = types ? seenAtFocus : QString();
        if (types && !lookedAround && Gate::needsContext(step))
            step.seen = wordsAround(step.focus);
        if (!action.window.isEmpty() && !action.window.startsWith("workspace:") && !step.window.isValid()) {
            finishSteps(QStringLiteral("that window is gone."), false);
            return;
        }
        if (types && !lookedAround && Gate::needsContext(step) && !saysEnough(step.seen) && parts.reader->available()) {
            --q->m_stepCount;
            lookAround(step);
            return;
        }
        judge(step, {});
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
        action.text.truncate(enter + 1);
        call.steps.insert(call.next + 1, rest);
    }

    void findFocus(const Window &window) {
        parts.eyes->focused(window, within([this](const Element &element) {
            if (!element.isValid() && doubt == Lost && !Gate::isTerminal(keyboard)) {
                finishSteps(QStringLiteral("this app doesn't say which field has the keyboard now. Click the field you mean, and then type."), false);
                return;
            }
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
    Gate::Verdict verdictOn(const Gate::Step &step, const Window &end) const {
        const Gate::Rules rules{parts.settings->confirm(), parts.settings->privateApps()};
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
            asked = verdict;
            askedFor = Tools::inWords(step.action, seen);
            askedIn = step.window.appClass;
            set(&Assistant::m_confirmation,
                QVariantMap{{"title", verdict.title}, {"detail", verdict.detail}, {"kind", verdict.kind}, {"seconds", parts.answerWithin}},
                &Assistant::confirmationChanged);
            slow.stop();
            countdown.start();
            setState("confirming");
            // Whatever the user is typing elsewhere goes here now, where Enter
            // means no.
            setKeyboard(true);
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
                afterWindowOpens(finished);
            return;
        case Action::Focus:
        case Action::CloseWindow: {
            const QString command = action.window.startsWith("workspace:") ? Hyprland::toWorkspace(action.window.mid(10))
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
        if (action.type == Action::Scroll && !where && step.window.isValid() && (!step.window.geometry.contains(pointer) || panel.contains(pointer)))
            where = step.window.geometry.center();
        doingIn = step.window;
        perform(exact, where, action.end, finished);
    }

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
            connect(parts.hands, &Hands::finished, this, [this, done, task = this->task, go = this->go](Hands::Outcome outcome, const QString &error) {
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
        if (Apps::isAddress(target) || target.startsWith('/') || target.startsWith("~/"))
            return parts.apps->open(target, error);
        const App app = parts.apps->find(target);
        if (app.isValid())
            return parts.apps->launch(app, error);
        *error = tr("There is no app called “%1”.").arg(target.left(60));
        return false;
    }

    // An app takes a moment to show its window, or never does.
    void afterWindowOpens(std::function<void()> then) {
        auto *wait = new QObject(this);
        const auto finish = [wait, then = std::move(then)] {
            wait->deleteLater();
            wait->disconnect();
            then();
        };
        auto *limit = new QTimer(wait);
        limit->setSingleShot(true);
        connect(limit, &QTimer::timeout, wait, finish);
        connect(parts.hyprland, &Hyprland::happened, wait, [limit](const QString &name) {
            // The window is there; its contents need a moment more.
            if (name == "openwindow" || name == "activewindowv2")
                limit->start(180);
        });
        limit->start(4000);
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
        if (action.type == Action::Type_ || action.type == Action::Key) {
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
        } else if (action.type == Action::Focus || action.type == Action::Open || action.type == Action::CloseWindow) {
            // Which window that is shows once it is there.
            keyboard = byAddress(action.type == Action::Focus ? action.window : QString(), seen.windows);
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
    QString typedAt(const Window &window) const { return typed.value(window.address); }

    // Ends the call, all done or stopped at the step where it went wrong.
    void finishSteps(const QString &wrong, bool ok) {
        const Call finished = call;
        ++go;
        call.open = false;
        held = cutShort = false;
        approved.clear();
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
            answer(id, lines.join('\n'), all);
        });
    }

    void silence() {
        if (voicePhase.isEmpty())
            return;
        // Also while it is being turned into text: nobody wants it any more.
        parts.voice->cancel();
        setVoicePhase({});
    }

    // — The user takes over —

    void userKey(bool types) {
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
    if (down) {
        d->shownByPress = !m_wantsKeyboard;
        if (d->shownByPress)
            show();
        if (d->parts.voice->available())
            d->holding.start();
        return;
    }
    const bool tapped = d->holding.isActive() || !d->parts.voice->listening();
    d->holding.stop();
    if (!tapped)
        finishListening();
    else if (!d->shownByPress)
        toggle();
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
        for (const Monitor &monitor : d->parts.hyprland->monitors())
            if (monitor.focused)
                d->set(&Assistant::m_screen, monitor.name, &Assistant::screenChanged);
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
    const QString request = text.trimmed();
    if (request.isEmpty())
        return;
    if (!d->running) {
        if (d->base == "hidden")
            show();
        d->begin(request);
        return;
    }
    // More to go on for the task that is running. It may just be a stop.
    const Instant::Command command = Instant::match(request, *d->parts.apps, {});
    if (command.own == "stop") {
        stop();
        return;
    }
    if (d->call.instant) {
        static const QRegularExpression no("^\\W*(no|nope|nee|never ?mind|forget it|laat maar|toch niet|niet doen)([\\s,]+(thanks|thank you|bedankt|dank je|dank je wel))?\\W*$",
                                           QRegularExpression::CaseInsensitiveOption);
        const QString all = d->said.join('\n') + '\n' + request;
        if (no.match(request).hasMatch()) {
            if (d->base == "confirming")
                confirm(false);
            else
                stop();
            return;
        }
        d->end("ready");
        d->begin(all);
        return;
    }
    // What it turns out to be about isn't in the first words any more.
    d->lesson.clear();
    d->parts.history->add("request", request);
    d->said << request;
    d->set(&Assistant::m_request, request, &Assistant::requestChanged);
    if (d->engine && d->sent)
        d->engine->steer(request);
    d->setKeyboard(false);
    if (d->base == "confirming")
        confirm(false);
    else if (d->base == "paused")
        resume();
    else
        d->release();
}

void Assistant::prepare() {
    if (d->running || d->parts.hyprland->locked() || !d->attach())
        return;
    d->engine->warmUp();
    d->parts.hands->getReady();
    // The first look at an app's controls is the slow one; have it over with.
    d->parts.eyes->look(d->looking(), [](const Observation &, const QString &) {});
}

void Assistant::startListening() {
    if (d->base == "hidden")
        show();
    if (!d->parts.voice->available()) {
        if (!d->running)
            d->problem(d->parts.voice->missing(), {});
        return;
    }
    d->setVoicePhase("listening");
    d->parts.voice->start();
    if (!d->running)
        prepare();
}

void Assistant::finishListening() {
    if (!d->parts.voice->listening())
        return;
    d->setVoicePhase("transcribing");
    d->parts.voice->finish();
}

void Assistant::stop() {
    d->parts.hands->halt();
    d->parts.eyes->cancel();
    d->silence();
    if (!d->running)
        return;
    if (d->engine)
        d->engine->interrupt();
    d->parts.history->add("stopped", m_request);
    d->setAnswer(tr("Stopped."));
    d->end("done");
    if (!m_wantsKeyboard)
        d->away.start(4000);
}

void Assistant::resume() {
    if (!d->running || d->base != "paused")
        return;
    d->interjecting = d->held = false;
    d->parts.hands->forgetPointer();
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
    told << why;
    d->call = {};
    // Calls that came in meanwhile are about a screen of before that.
    if (id.isEmpty() && !d->serving && !d->queue.isEmpty()) {
        id = d->queue.takeFirst().id;
        d->serving = true;
        for (const Private::Waiting &other : std::exchange(d->queue, {}))
            d->engine->answerTool(other.id, {QStringLiteral("Not done: the user took over in the meantime."), {}}, false);
    }
    // Without a call to answer the model is still thinking; its next step is
    // checked against the screen like any other.
    if (id.isEmpty())
        return;
    d->look(d->looking(), [this, id, told](const Observation &observation, const QString &error) {
        if (observation.isValid())
            d->saw(observation);
        d->answer(id, told.join('\n') + (observation.isValid() ? QString() : '\n' + error), false);
    });
}

void Assistant::confirm(bool yes) {
    if (!d->running || d->base != "confirming")
        return;
    d->countdown.stop();
    const Gate::Verdict asked = d->asked;
    d->set(&Assistant::m_confirmation, QVariantMap(), &Assistant::confirmationChanged);
    d->parts.history->add(yes ? "confirmed" : "declined", asked.title, d->askedIn, d->askedFor);
    d->setKeyboard(false);
    if (yes) {
        // Everything is looked at again: only this very step has a yes, and
        // only as long as it still is what the user saw.
        d->approved = asked.title + '\n' + asked.detail;
        d->approvedStep = d->call.next;
        --m_stepCount;
        d->startActing();
        return;
    }
    if (d->call.instant) {
        d->setAnswer(tr("Not done."));
        d->end("done");
        d->away.start(1400);
        return;
    }
    d->finishSteps(QStringLiteral("the user said no."), false);
}

void Assistant::retry() {
    if (!d->running && !d->said.isEmpty())
        d->begin(d->said.join('\n'), d->handedOver);
}

void Assistant::repair() {
    QString error;
    if (Accessibility::repair(&error))
        d->set(&Assistant::m_needsRepair, false, &Assistant::needsRepairChanged);
    else
        d->problem(error, {});
}

void Assistant::clearMarks() { d->set(&Assistant::m_marks, QVariantList(), &Assistant::marksChanged); }

void Assistant::startOver() {
    d->silence();
    if (d->running)
        stop();
    if (d->engine)
        d->engine->reset();
    clearMarks();
    d->setAnswer({});
    d->set(&Assistant::m_request, QString(), &Assistant::requestChanged);
    if (d->base != "hidden")
        d->setState("ready");
}

void Assistant::setPanelBox(const QRect &box) { d->panel = box; }
