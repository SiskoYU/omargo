#pragma once

#include <QCoreApplication>
#include <QDateTime>
#include <QObject>
#include <QPointF>
#include <QQmlContext>
#include <QQmlEngine>
#include <QRect>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include "learned.h"
#include "progress.h"
#include "settings.h"
#include "voice.h"

// Stand-ins for what the QML talks to, with the same properties, signals and
// invokables as the real ones. They do nothing but remember what was asked of
// them; a test or the gallery sets what they show. The texts are made up.

inline QString made(const char *text) { return QCoreApplication::translate("Fakes", text); }

class FakeAssistant : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString state MEMBER state NOTIFY stateChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    Q_PROPERTY(bool listening MEMBER listening NOTIFY listeningChanged)
    Q_PROPERTY(bool nameFirst MEMBER nameFirst NOTIFY stateChanged)
    Q_PROPERTY(bool toldToWait MEMBER toldToWait NOTIFY stateChanged)
    Q_PROPERTY(bool missesName MEMBER missesName NOTIFY stateChanged)
    Q_PROPERTY(QString waitsFor MEMBER waitsFor NOTIFY stateChanged)
    Q_PROPERTY(bool shown READ shown NOTIFY shownChanged)
    Q_PROPERTY(bool docked MEMBER docked NOTIFY dockedChanged)
    Q_PROPERTY(bool unseen MEMBER unseen NOTIFY unseenChanged)
    Q_PROPERTY(QStringList upcomingActions MEMBER upcomingActions NOTIFY upcomingActionsChanged)
    Q_PROPERTY(QStringList plan MEMBER plan NOTIFY planChanged)
    Q_PROPERTY(int planPart MEMBER planPart NOTIFY planChanged)
    Q_PROPERTY(QVariantList planDone MEMBER planDone NOTIFY planChanged)
    Q_PROPERTY(bool heardMore MEMBER heardMore NOTIFY heardMoreChanged)
    Q_PROPERTY(QString howFar MEMBER howFar NOTIFY heardMoreChanged)
    Q_PROPERTY(Progress *progress READ progressModel CONSTANT)
    Q_PROPERTY(QString request MEMBER request NOTIFY requestChanged)
    Q_PROPERTY(QString answer MEMBER answer NOTIFY answerChanged)
    Q_PROPERTY(QString step MEMBER step NOTIFY stepChanged)
    Q_PROPERTY(int stepCount MEMBER stepCount NOTIFY stepChanged)
    Q_PROPERTY(bool slow MEMBER slow NOTIFY slowChanged)
    Q_PROPERTY(QVariantMap confirmation MEMBER confirmation NOTIFY confirmationChanged)
    Q_PROPERTY(QVariantMap problem MEMBER problem NOTIFY problemChanged)
    Q_PROPERTY(QPointF pointer MEMBER pointer NOTIFY pointerChanged)
    Q_PROPERTY(bool pointerVisible MEMBER pointerVisible NOTIFY pointerVisibleChanged)
    Q_PROPERTY(bool pointerLeaving MEMBER pointerLeaving NOTIFY pointerLeavingChanged)
    Q_PROPERTY(QVariantList marks MEMBER marks NOTIFY marksChanged)
    Q_PROPERTY(QString screen MEMBER screen NOTIFY screenChanged)
    Q_PROPERTY(bool wantsKeyboard MEMBER wantsKeyboard NOTIFY wantsKeyboardChanged)
    Q_PROPERTY(bool draft MEMBER draft)
    Q_PROPERTY(bool clickThrough MEMBER clickThrough NOTIFY clickThroughChanged)
    Q_PROPERTY(bool needsRepair MEMBER needsRepair NOTIFY needsRepairChanged)
    Q_PROPERTY(QString awaited MEMBER awaited NOTIFY awaitedChanged)

public:
    using QObject::QObject;

    QString state = "hidden", request, answer, step, screen, waitsFor;
    int stepCount = 0;
    bool listening = false, nameFirst = false, toldToWait = false, missesName = false, slow = false, away = false, pointerVisible = false, pointerLeaving = false, wantsKeyboard = false, draft = false, clickThrough = false, needsRepair = false;
    // The strip under the desktop's bar, rather than the small panel.
    bool docked = false, unseen = false;
    QStringList upcomingActions, plan;
    int planPart = 0;
    QVariantList planDone;
    bool heardMore = false;
    QString howFar;
    void follow(const QStringList &parts, int part) {
        plan = parts;
        planPart = part;
        planDone.clear();
        for (int i = 0; i < parts.size(); ++i)
            planDone << (i < part);
        emit planChanged();
    }
    Progress progress;
    Progress *progressModel() { return &progress; }
    void setDocked(bool there) {
        docked = there;
        emit dockedChanged();
    }
    void expect(const QStringList &next) {
        upcomingActions = next;
        emit upcomingActionsChanged();
    }
    QVariantMap confirmation, problem;
    QPointF pointer;
    QVariantList marks;

    QStringList calls;
    QRect box, hanging;
    // The monitors that the arrow was on the screen of.
    QList<QRect> drawn;

    bool busy() const { return QStringList{"thinking", "acting", "confirming", "paused"}.contains(state); }
    bool shown() const { return state != "hidden" && !away; }
    // Something else shows it now, or no longer.
    void setAway(bool gone) {
        away = gone;
        emit shownChanged();
    }
    // The states in which the real one has the keyboard here.
    void become(const QString &next) {
        const bool keyboard = !QStringList{"hidden", "hearing", "thinking", "acting", "paused"}.contains(next);
        if (wantsKeyboard != keyboard) {
            wantsKeyboard = keyboard;
            emit wantsKeyboardChanged();
        }
        state = next;
        emit stateChanged();
        emit shownChanged();
    }

    Q_INVOKABLE void listen(bool on) {
        calls << (on ? "listen" : "don't listen");
        listening = on;
        emit listeningChanged();
        become(on ? "hearing" : "hidden");
    }
    Q_INVOKABLE void toggle() { calls << "toggle"; }
    Q_INVOKABLE void show() {
        calls << "show";
        wantsKeyboard = true;
        emit wantsKeyboardChanged();
    }
    Q_INVOKABLE void hide() {
        calls << "hide";
        become("hidden");
    }
    Q_INVOKABLE void putAway() {
        calls << "putAway";
        setDocked(false);
    }
    // Omargo begins with it before this is over.
    Q_INVOKABLE void ask(const QString &text) {
        calls << "ask " + text;
        if (!asked.isEmpty())
            becomeHere(asked);
    }
    // The keyboard stays where it is.
    void becomeHere(const QString &next) {
        state = next;
        emit stateChanged();
    }
    QString asked;
    Q_INVOKABLE void prepare() { calls << "prepare"; }
    Q_INVOKABLE void startListening() {
        calls << "startListening";
        become("listening");
    }
    Q_INVOKABLE void finishListening() {
        calls << "finishListening";
        become("transcribing");
    }
    Q_INVOKABLE void stop() { calls << "stop"; }
    Q_INVOKABLE void pause() { calls << "pause"; }
    Q_INVOKABLE void resume() { calls << "resume"; }
    Q_INVOKABLE void confirm(bool yes) { calls << (yes ? "confirm yes" : "confirm no"); }
    Q_INVOKABLE void retry() { calls << "retry"; }
    Q_INVOKABLE void repair() { calls << "repair"; }
    Q_INVOKABLE void clearMarks() { calls << "clearMarks"; }
    QString awaited;
    Q_INVOKABLE void stopAwaiting() { calls << "stopAwaiting"; }
    Q_INVOKABLE void startOver() { calls << "startOver"; }
    Q_INVOKABLE void setPanelBox(const QRect &panel, const QRect &under) {
        box = panel;
        hanging = under;
    }
    Q_INVOKABLE void pointerDrawn(const QRect &monitor) { drawn << monitor; }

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
    void pressed();
    void settingsRequested();
    void ownWindowDone(const QString &title);
};

class FakeProviders : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList list MEMBER list NOTIFY changed)
    Q_PROPERTY(QVariantMap current READ current NOTIFY changed)
    Q_PROPERTY(bool hearsNow MEMBER hearsNow NOTIFY changed)

public:
    explicit FakeProviders(Settings *settings, QObject *parent = nullptr) : QObject(parent), m_settings(settings) {
        connect(settings, &Settings::changed, this, &FakeProviders::changed);
        const QString here = made("Your screen stays on this PC.");
        auto add = [this](const QString &id, const QString &name, const QString &kind, const QString &about,
                          const QString &privacy, const QString &state, const QString &status, const QVariantMap &more = {}) {
            QVariantMap one{{"id", id}, {"name", name}, {"kind", kind}, {"about", about}, {"privacy", privacy},
                            {"leavesPc", kind != "local"}, {"state", state}, {"status", status}, {"address", ""},
                            {"addressable", kind == "local"}, {"hasKey", false}, {"model", ""}, {"models", QVariantList()},
                            {"link", "https://example.org/" + id}, {"proof", state == "ready" ? "found" : ""}, {"testedOn", ""},
                            {"preview", QStringList{"openai", "anthropic", "gemini", "mistral", "openrouter", "omarchy"}.contains(id)}};
            one.insert(more);
            list << one;
        };
        auto model = [](const QString &id, const QString &name, bool fits, const QString &note) {
            return QVariantMap{{"id", id}, {"name", name}, {"fits", fits}, {"note", note}};
        };
        add("ollama", "Ollama", "local", made("Runs open models on your own graphics card."), here, "ready", made("Ready"),
            {{"address", "http://localhost:11434"}, {"model", "seer:8b"},
             {"comparison", QVariantMap{{"running", false}, {"scores", QVariantList()}, {"message", ""}}},
             {"models", QVariantList{model("seer:8b", "Seer 8B", true, made("A good fit for this PC")),
                                     model("seer:30b", "Seer 30B", false, made("Needs 20 GB of video memory; this PC has 12 GB"))}}});
        add("llamacpp", "llama.cpp", "local", made("A small, fast server for a model you downloaded."), here, "missing",
            made("Nothing answers at localhost:8080. Start llama-server, or change the address."), {{"address", "http://localhost:8080"}});
        add("custom", made("Another server"), "local", made("A server that speaks OpenAI's Chat Completions, with pictures and tools."), here, "missing",
            made("No address yet"), {{"link", ""}});
        add("chatgpt", "ChatGPT", "subscription", made("With your Plus, Pro or Business plan."),
            made("Your screen goes to OpenAI while Omargo works on a request."), "ready", made("Using ChatGPT plan"),
            {{"model", "large"}, {"models", QVariantList{model("large", "Large", true, ""), model("small", "Small", true, made("Faster"))}},
             {"tests", "Large"}, {"canBeFast", true}, {"fast", false}, {"account", "you@example.org"}});
        add("codex", "Codex", "subscription", made("Through the Codex program on this PC."),
            made("Your screen goes to OpenAI while Omargo works on a request."), "signin", made("You are not signed in"),
            {{"command", "codex login"}, {"maker", "OpenAI"}, {"tests", "Large"}});
        add("anthropic", "Claude", "key", made("With an API key from Anthropic."),
            made("Your screen goes to Anthropic while Omargo works on a request."), "key", made("Needs a key"));
        QVariantList many;
        for (int i = 1; i <= 30; ++i)
            many << model(QString("house/model-%1").arg(i), QString("Model %1").arg(i), true, "");
        add("openrouter", "OpenRouter", "key", made("Hundreds of models behind one key."),
            made("Your screen goes to OpenRouter, and on to the company that runs the model."), "ready", made("Ready"),
            {{"model", "house/model-3"}, {"models", many}, {"tests", "Model 3"}});
    }

    QVariantList list;
    QStringList calls;
    bool hearsNow = false;

    QVariantMap current() const { return find(m_settings->provider()); }
    Q_INVOKABLE QVariantMap find(const QString &id) const {
        for (const QVariant &one : list)
            if (one.toMap().value("id") == id)
                return one.toMap();
        return {};
    }
    void change(const QString &id, const QVariantMap &values) {
        for (QVariant &one : list) {
            QVariantMap map = one.toMap();
            if (map.value("id") == id) {
                map.insert(values);
                one = map;
            }
        }
        emit changed();
    }

    // As if none of what is typed is an address.
    bool keepsAddress = false;
    Q_INVOKABLE void refresh() { calls << "refresh"; }
    Q_INVOKABLE void refreshOne(const QString &id) { calls << "refreshOne " + id; }
    Q_INVOKABLE void choose(const QString &id) {
        calls << "choose " + id;
        m_settings->setProvider(id);
    }
    Q_INVOKABLE void setModel(const QString &id, const QString &model) {
        calls << "setModel " + id + " " + model;
        change(id, {{"model", model}});
    }
    Q_INVOKABLE void setFast(const QString &id, bool fast) {
        calls << QString("setFast %1 %2").arg(id, fast ? "on" : "off");
        change(id, {{"fast", fast}});
    }
    Q_INVOKABLE void setAddress(const QString &id, const QString &address) {
        calls << "setAddress " + id + " " + address;
        if (keepsAddress)
            return;
        // The real one tidies up as well.
        change(id, {{"address", address.endsWith('/') ? address.chopped(1) : address}});
    }
    Q_INVOKABLE void setKey(const QString &id, const QString &key) { calls << "setKey " + id + " " + key; }
    Q_INVOKABLE void removeKey(const QString &id) { calls << "removeKey " + id; }
    Q_INVOKABLE void signIn(const QString &id) { calls << "signIn " + id; }
    Q_INVOKABLE void cancelSignIn() { calls << "cancelSignIn"; }
    Q_INVOKABLE void signOut(const QString &id) { calls << "signOut " + id; }
    Q_INVOKABLE void test(const QString &id) { calls << "test " + id; }
    void testSays(const QString &id, bool ok, const QString &message) {
        if (ok)
            change(id, {{"proof", "tested"}, {"testedOn", QDate::currentDate().toString(Qt::ISODate)}});
        emit tested(id, ok, message);
    }
    Q_INVOKABLE void tune(const QString &id, const QString &option, const QVariant &value) {
        calls << "tune " + id + " " + option + " " + value.toString();
        QVariantMap tuning = find(id).value("tuning").toMap();
        tuning[option] = value;
        // What was compared before is about how it was.
        change(id, {{"tuning", tuning}, {"comparison", QVariantMap{{"running", false}, {"scores", QVariantList()}, {"message", ""}}}});
    }
    Q_INVOKABLE void setAutomatic(const QString &id, bool on) {
        calls << "setAutomatic " + id + (on ? " true" : " false");
        QVariantMap tuning = find(id).value("tuning").toMap();
        tuning["automatic"] = on;
        change(id, {{"tuning", tuning}});
    }
    Q_INVOKABLE void findBest(const QString &id) {
        calls << "findBest " + id;
        change(id, {{"search", QVariantMap{{"running", true}, {"message", ""}, {"stage", "loading"}, {"way", 0}, {"ways", 4}}}});
    }
    Q_INVOKABLE void stopFinding(const QString &id) {
        calls << "stopFinding " + id;
        change(id, {{"search", QVariantMap{{"running", false}, {"message", "You stopped this. Nothing was changed."}}}});
    }
    Q_INVOKABLE void resetTuning(const QString &id) { calls << "resetTuning " + id; }
    Q_INVOKABLE void compare(const QString &id) {
        calls << "compare " + id;
        change(id, {{"comparison", QVariantMap{{"running", true}, {"scores", QVariantList()}, {"message", ""}}}});
    }
    void compareSays(const QString &id, const QVariantList &scores, bool over, const QString &message) {
        change(id, {{"comparison", QVariantMap{{"running", !over}, {"scores", scores}, {"message", message}}}});
        emit compared(id, scores, over, message);
    }
    Q_INVOKABLE void cancelComparing(const QString &id) { calls << "cancelComparing " + id; }

signals:
    void changed();
    void engineChanged();
    void signInFinished(const QString &id, bool ok, const QString &message);
    void tested(const QString &id, bool ok, const QString &message);
    void compared(const QString &id, const QVariantList &scores, bool over, const QString &message);

private:
    Settings *m_settings;
};

class FakeVoice : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available MEMBER available NOTIFY availableChanged)
    Q_PROPERTY(bool listening MEMBER listening NOTIFY listeningChanged)
    Q_PROPERTY(bool speaking MEMBER speaking NOTIFY speakingChanged)
    Q_PROPERTY(QString obstacle MEMBER obstacle NOTIFY obstacleChanged)
    Q_PROPERTY(QString modelState MEMBER modelState NOTIFY modelChanged)
    Q_PROPERTY(QString modelTrouble MEMBER modelTrouble NOTIFY modelChanged)
    Q_PROPERTY(QString recognizer READ recognizer NOTIFY modelChanged)
    Q_PROPERTY(bool hasRecognizer READ hasRecognizer NOTIFY modelChanged)
    Q_PROPERTY(qreal level MEMBER level NOTIFY levelChanged)

public:
    using QObject::QObject;
    bool available = true, listening = false, speaking = false, writes = true;
    QString obstacle, modelState, modelTrouble;
    qreal level = 0;
    int fetched = 0;
    Q_INVOKABLE QVariantList models() const { return Voice::models(); }
    Q_INVOKABLE void fetchModel() {
        ++fetched;
        becomes("fetching");
    }
    void becomes(const QString &state, const QString &trouble = {}) {
        modelState = state;
        modelTrouble = trouble;
        emit modelChanged();
    }
    Q_INVOKABLE bool canWrite() const { return writes; }
    // Omarchy's own, for when Voxtype isn't there.
    bool voxtype = true;
    int looked = 0;
    bool knows = true; // The chosen language.
    bool hasRecognizer() const { return (available && writes) || !knows; }
    QString recognizer() const { return !writes ? QString() : voxtype ? QStringLiteral("voxtype") : QStringLiteral("omarchy"); }
    Q_INVOKABLE bool hasVoxtype() const { return voxtype; }
    Q_INVOKABLE QVariantMap advice() const {
        QVariantMap how{{"name", "Voxtype"}, {"command", "omarchy install dictation voxtype"}, {"note", "It also becomes the dictation of your desktop."}};
        if (!knows)
            how["problem"] = "Omarchy's speech recognition doesn't know Swedish.";
        return how;
    }
    Q_INVOKABLE void lookAgain(bool = false) {
        ++looked;
        emit availableChanged();
        emit modelChanged();
    }
    Q_INVOKABLE QVariantList languages() const {
        return {QVariantMap{{"id", "nl"}, {"name", "Dutch"}, {"note", "Nederlands"}},
                QVariantMap{{"id", "en"}, {"name", "English"}, {"note", ""}}};
    }
    void hear(qreal loud) {
        level = loud;
        emit levelChanged();
    }

signals:
    void availableChanged();
    void listeningChanged();
    void speakingChanged();
    void obstacleChanged();
    void modelChanged();
    void levelChanged();
};

class FakeSpeaker : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available MEMBER available NOTIFY availableChanged)
    Q_PROPERTY(QVariantList voices MEMBER voices NOTIFY availableChanged)

public:
    using QObject::QObject;
    bool available = true;
    QVariantList voices;
    int looked = 0;
    Q_INVOKABLE void lookAgain() { ++looked; }

signals:
    void availableChanged();
};

class FakeBrowsers : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available MEMBER available NOTIFY changed)
    Q_PROPERTY(bool telling MEMBER telling NOTIFY changed)
    Q_PROPERTY(QString names MEMBER names NOTIFY changed)
    Q_PROPERTY(QString problem MEMBER problem NOTIFY changed)

public:
    using QObject::QObject;
    bool available = true, telling = false, fails = false;
    QString names = "Chromium", problem;
    Q_INVOKABLE void set(bool on) {
        telling = on && !fails;
        problem = fails ? "It can't be changed." : "";
        emit changed();
    }
    Q_INVOKABLE void refresh() {}

signals:
    void changed();
};

class FakeDebugLog : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool on MEMBER on NOTIFY changed)
    Q_PROPERTY(QString path MEMBER path NOTIFY changed)
    Q_PROPERTY(QString place MEMBER path NOTIFY changed)
    Q_PROPERTY(QString problem MEMBER problem NOTIFY changed)
    Q_PROPERTY(int marked MEMBER marked NOTIFY markedChanged)

public:
    using QObject::QObject;
    bool on = false;
    QString path, problem;
    int marked = 0;
    Q_INVOKABLE void mark(const QString & = {}) {
        ++marked;
        emit markedChanged();
    }
    Q_INVOKABLE void clear() { setProperty("path", QString()); }

signals:
    void changed();
    void markedChanged();
};

class FakeBarIcon : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available MEMBER available NOTIFY changed)
    Q_PROPERTY(bool shown MEMBER shown NOTIFY changed)
    Q_PROPERTY(bool busy MEMBER busy NOTIFY changed)
    Q_PROPERTY(QString problem MEMBER problem NOTIFY changed)

public:
    using QObject::QObject;
    bool available = true, shown = false, busy = false;
    QString problem;
    Q_INVOKABLE void set(bool on) {
        shown = on;
        emit changed();
    }
    int refreshed = 0;
    Q_INVOKABLE void refresh() { ++refreshed; }

signals:
    void changed();
};

class FakeHistory : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;
    QVariantList entries;

    // One ordinary day, and one before it.
    void fill() {
        const QDateTime now = QDateTime::currentDateTime(), noon(now.date(), QTime(0, 5));
        auto add = [this](const QDateTime &time, const char *kind, const QString &text, const QString &app = {}, const QString &outcome = {}) {
            entries << QVariantMap{{"time", time.toString(Qt::ISODate)}, {"kind", kind}, {"text", text}, {"app", app}, {"outcome", outcome}};
        };
        add(noon.addSecs(200), "answer", made("The message is on its way."));
        add(noon.addSecs(190), "confirmed", made("Send this message?"), "Mail");
        add(noon.addSecs(180), "step", made("Type 84 characters"), "Mail", "ok");
        add(noon.addSecs(170), "step", made("Click “New message”"), "Mail", "ok");
        add(noon.addSecs(160), "request", made("Write to the printer that the posters can be collected on Friday"));
        add(noon.addSecs(60), "problem", made("Ollama isn't running."));
        add(noon.addSecs(50), "request", made("Where do I turn on dark mode here?"));
        add(noon.addDays(-1).addSecs(40000), "stopped", {});
        add(noon.addDays(-1).addSecs(39900), "declined", made("Delete 14 files?"), "Files");
        add(noon.addDays(-1).addSecs(39800), "request", made("Clean up my downloads"));
    }

    Q_INVOKABLE QVariantList recent(int count = 200) const { return entries.mid(0, count); }
    Q_INVOKABLE void clear() {
        entries.clear();
        emit changed();
    }
    Q_INVOKABLE QString path() const { return "history.jsonl"; }

signals:
    void changed();
};

class FakeShortcut : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString problem MEMBER problem NOTIFY problemChanged)

public:
    explicit FakeShortcut(Settings *settings, QObject *parent = nullptr) : QObject(parent), m_settings(settings) {}
    QString problem;
    // The one that is taken already.
    QString taken;

    Q_INVOKABLE bool set(const QString &keys) {
        problem = keys == taken ? made("The desktop already uses that one.") : QString();
        emit problemChanged();
        if (problem.isEmpty())
            m_settings->setShortcut(keys);
        return problem.isEmpty();
    }

signals:
    void problemChanged();

private:
    Settings *m_settings;
};

class FakeBinds : public QObject {
    Q_OBJECT

public:
    QVariantMap known{{"count", 128}, {"examples", QVariantList{QVariantMap{{"does", "Full screen"}, {"keys", "super + F"}},
                                                                QVariantMap{{"does", "Next workspace"}, {"keys", "super + TAB"}},
                                                                QVariantMap{{"does", "Clipboard manager"}, {"keys", "super + ctrl + V"}}}}};
    Q_INVOKABLE QVariantMap introduction() const { return known; }
};

// As if some AIs were compared before, or are at it now.
class FakeSpeedReport : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList candidates MEMBER candidates NOTIFY changed)
    Q_PROPERTY(int picked READ picked NOTIFY changed)
    Q_PROPERTY(int minutes READ picked NOTIFY changed)
    Q_PROPERTY(bool running MEMBER running NOTIFY changed)
    Q_PROPERTY(QVariantMap now MEMBER now NOTIFY changed)
    Q_PROPERTY(QVariantList results MEMBER results NOTIFY changed)
    Q_PROPERTY(QString advice MEMBER advice NOTIFY changed)

public:
    FakeSpeedReport() {
        const auto model = [](const QString &ai, const QString &id, const QString &name, bool picked) {
            return QVariantMap{{"key", ai + "\n" + id}, {"name", name}, {"about", ""}, {"picked", picked}};
        };
        candidates = {QVariantMap{{"id", "ollama"}, {"name", "Ollama"}, {"kind", "local"}, {"models", QVariantList{model("ollama", "seer:8b", "Seer 8B", false)}}},
                      QVariantMap{{"id", "chatgpt"}, {"name", "ChatGPT"}, {"kind", "subscription"},
                                  {"models", QVariantList{model("chatgpt", "large", "Large", true), model("chatgpt", "small", "Small", false)}}}};
    }
    static QVariantMap result(const QString &id, const QString &model, const QString &name, const QString &through, double first, int right = 6, int hit = 2, const QString &problem = {}, double found = 0) {
        return {{"found", found}, {"key", id + "\n" + model}, {"id", id}, {"model", model}, {"name", name}, {"through", through}, {"first", first}, {"fastest", first * 0.8}, {"slowest", first * 1.6},
                {"whole", first * 1.7}, {"asked", 6}, {"right", right}, {"aimed", 2}, {"hit", hit}, {"late", 0}, {"started", -1.0}, {"day", "2026-12-30"}, {"problem", problem}};
    }
    int picked() const {
        int count = 0;
        for (const QVariant &ai : candidates)
            for (const QVariant &one : ai.toMap()["models"].toList())
                count += one.toMap()["picked"].toBool();
        return count;
    }
    QVariantList candidates, results;
    QVariantMap now;
    QString advice;
    bool running = false;
    QStringList calls;
    Q_INVOKABLE void look() { calls << "look"; }
    Q_INVOKABLE void pick(const QString &key, bool on) {
        calls << QString("pick %1 %2").arg(QString(key).replace('\n', ' '), on ? "on" : "off");
        for (QVariant &ai : candidates) {
            QVariantMap map = ai.toMap();
            QVariantList models = map["models"].toList();
            for (QVariant &one : models)
                if (QVariantMap each = one.toMap(); each["key"] == key) {
                    each["picked"] = on;
                    one = each;
                }
            map["models"] = models;
            ai = map;
        }
        emit changed();
    }
    Q_INVOKABLE void start() { calls << "start"; }
    Q_INVOKABLE void stop() { calls << "stop"; }
    Q_INVOKABLE void clear() { calls << "clear"; }
    Q_INVOKABLE void copy() { calls << "copy"; }

signals:
    void changed();
};

class FakeSmallModel : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool hasKey MEMBER hasKey NOTIFY changed)
    Q_PROPERTY(bool mayLook MEMBER mayLook NOTIFY changed)
    Q_PROPERTY(QString trouble MEMBER trouble NOTIFY changed)
    Q_PROPERTY(QString outcome MEMBER outcome NOTIFY changed)
    Q_PROPERTY(bool testing MEMBER testing NOTIFY changed)
    Q_PROPERTY(QString hereState MEMBER hereState NOTIFY changed)
    Q_PROPERTY(QString hereSays MEMBER hereSays NOTIFY changed)

public:
    // The one on this PC, and how it is with that.
    void isHere(const QString &state, const QString &says) {
        hereState = state;
        hereSays = says;
        hasKey = state == "works";
        emit changed();
    }
    Q_INVOKABLE void fetchHere() { isHere("fetching", "Downloading d3: 0% of 5.8 GB."); }
    Q_INVOKABLE void stopFetchingHere() { isHere("missing", "It takes one download of 5.8 GB."); }
    QString hereState = "unknown", hereSays;
    int tests = 0;
    Q_INVOKABLE void test() {
        ++tests;
        testing = true;
        emit changed();
    }
    Q_INVOKABLE void setKey(const QString &key, bool andTest) {
        given << key;
        if (andTest)
            test();
        hasKey = true;
        emit changed();
    }
    Q_INVOKABLE void removeKey() {
        hasKey = false;
        emit changed();
    }
    bool hasKey = false, testing = false, mayLook = false;
    QString trouble, outcome;
    QStringList given;

signals:
    void changed();
};

// All of them, made known to an engine under the names the QML uses.
struct Fakes {
    explicit Fakes(const QString &settingsFile)
        : settings(settingsFile), learned(settingsFile + ".learned"), providers(&settings), shortcut(&settings) {}

    Settings settings;
    Learned learned;
    FakeAssistant assistant;
    FakeProviders providers;
    FakeVoice voice;
    FakeSpeaker speaker;
    FakeBarIcon barIcon;
    FakeBrowsers browsers;
    FakeDebugLog debugLog;
    FakeHistory history;
    FakeShortcut shortcut;
    FakeBinds binds;
    FakeSmallModel decider;
    FakeSpeedReport speedReport;

    void introduce(QQmlEngine *engine) {
        QQmlContext *context = engine->rootContext();
        context->setContextProperty("settings", &settings);
        context->setContextProperty("learned", &learned);
        context->setContextProperty("assistant", &assistant);
        context->setContextProperty("providers", &providers);
        context->setContextProperty("voice", &voice);
        context->setContextProperty("speaker", &speaker);
        context->setContextProperty("barIcon", &barIcon);
        context->setContextProperty("browsers", &browsers);
        context->setContextProperty("debugLog", &debugLog);
        context->setContextProperty("history", &history);
        context->setContextProperty("shortcut", &shortcut);
        context->setContextProperty("binds", &binds);
        context->setContextProperty("decider", &decider);
        context->setContextProperty("speedReport", &speedReport);
    }
};
