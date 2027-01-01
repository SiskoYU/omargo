#pragma once

// A pretend desktop with the whole of Omargo on it: its keyboard, mouse, eyes and
// programs reach nothing outside the test. The Gate is the real one.

#include <QtTest>

#include "apps.h"
#include "assistant.h"
#include "binds.h"
#include "engine.h"
#include "eyes.h"
#include "fakemicrophone.h"
#include "fakes.h"
#include "hands.h"
#include "debuglog.h"
#include "history.h"
#include "learned.h"
#include "providers.h"
#include "reader.h"
#include "recorder.h"
#include "fakedecider.h"
#include "secrets.h"
#include "settings.h"
#include "speaker.h"
#include "takeover.h"
#include "voice.h"

class FakeEngine : public Engine {
public:
    struct Answer {
        QString id, text;
        int pictures;
        bool ok;
    };
    QStringList sent, steered;
    QList<bool> asides; // Whether each of what was steered could wait.
    QList<qsizetype> sounds; // How many came with each request.
    QList<int> shown; // The same for pictures.
    QList<QByteArray> heard;
    QList<Answer> answers;
    int interrupted = 0, setUps = 0, warm = 0, resets = 0;

    QString instructions;
    void setUp(const QString &told, const QJsonArray &) override {
        ++setUps;
        instructions = told;
    }
    void warmUp() override { ++warm; }
    void send(const Message &message) override {
        sent << message.text;
        sounds << message.sounds.size();
        shown << int(message.pictures.size());
    }
    void answerTool(const QString &id, const Message &result, bool ok) override { answers << Answer{id, result.text, int(result.pictures.size()), ok}; }
    void steer(const Message &message) override {
        steered << message.text;
        heard << message.sounds;
        asides << message.aside;
    }
    void interrupt() override { ++interrupted; }
    // As if it is set to work in another way, see Engine::Manner.
    Manner ways;
    Manner manner() const override { return ways; }
    // What went outside the conversation, and with which tools.
    QStringList apart;
    QJsonArray toolsApart;
    int calls = 1;
    int proposed() const override { return calls; }
    void sendApart(const QString &, const QJsonArray &tools, const Message &message) override {
        toolsApart = tools;
        apart << message.text;
        pictures += int(message.pictures.size());
    }
    int pictures = 0;
    QStringList remembered;
    void remember(const QString &asked, const QString &outcome) override { remembered << asked + " -> " + outcome; }
    void reset() override { ++resets; }
    bool busy() const override { return false; }

    void act(const QByteArray &steps, const QString &id = "1") {
        emit toolCall(id, "act", QJsonDocument::fromJson("{\"steps\":" + steps + "}").object());
    }
    void control(const QByteArray &arguments, const QString &id = "1") { emit toolCall(id, "control", QJsonDocument::fromJson(arguments).object()); }
    void call(const QString &tool, const QJsonObject &arguments, const QString &id = "1") { emit toolCall(id, tool, arguments); }
};

// A program that isn't there, or one that pretends.
inline QString program(const QTemporaryDir &directory, const QString &name, const QByteArray &body) {
    const QString path = directory.path() + '/' + name;
    QFile file(path);
    if (file.open(QIODevice::WriteOnly))
        file.write("#!/bin/bash\ncd '" + directory.path().toUtf8() + "'\n" + body);
    file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return path;
}

class FakeSecrets : public Secrets {
public:
    // Its password is asked for, and nobody gives it.
    bool locked = false;
    void get(const QString &, std::function<void(const QString &)> done) override {
        if (!locked)
            done({});
    }
    void set(const QString &, const QString &, std::function<void(bool, const QString &)> done) override { done(true, {}); }
    void remove(const QString &, std::function<void()> done) override {
        if (done)
            done();
    }
};

// The user may have a local AI running, which is none of a test's business.
inline ProviderPlaces nowhere() {
    const QString closed = "http://127.0.0.1:1";
    ProviderPlaces places;
    places.ollama = places.lmStudio = closed;
    places.llamaCpp = {closed, closed};
    places.openAi = places.anthropic = places.gemini = places.mistral = places.openRouter = closed;
    places.claudeCode = places.antigravity = places.grok = "/nonexistent/program";
    return places;
}

class FakeProviders : public Providers {
public:
    FakeProviders(Settings *settings, Secrets *secrets, const ProviderPlaces &places = nowhere()) : Providers(settings, secrets, places) {}
    FakeEngine fake;
    bool ready = true, takesSound = false;
    // Looks whether it is there until told that it is.
    bool looks = false;
    QList<std::function<void()>> waiting;
    bool isLooking() const override { return looks; }
    void whenKnown(const std::function<void()> &then) override { waiting << then; }
    bool hears() const override { return takesSound; }
    Engine *engine(QString *why) override {
        if (!ready && why)
            *why = "Not ready.";
        return ready ? &fake : nullptr;
    }
};

class FakeEyes : public Eyes {
public:
    FakeEyes(Hyprland *hyprland, FakeHyprland *desktop) : Eyes(hyprland), desktop(desktop) {}
    FakeHyprland *desktop;
    QList<Element> elements;
    // Another screen than the usual one, as it is at that moment.
    std::function<Observation(const Request &)> screen;
    int looks = 0, inspected = 0;
    // How long a picture takes.
    int takes = 0;
    bool same = true;
    std::function<bool()> looksSame; // Or as it is at that moment.
    // Why there is no new picture.
    QString fails;
    // For each look its own, the last one for all after it.
    QList<QList<Element>> inTurn;
    QList<Request> requests;
    QList<QRect> covered;
    // What has the keyboard now, going by the tree.
    Element holder;
    // The same, asked at that very moment.
    std::function<Element()> holds;
    // So many times it hasn't got round to saying it, unless it gets more time;
    // below 0 that doesn't help either.
    int hesitates = 0;
    QList<bool> patience; // Of each time it was asked.
    void focused(const Window &, std::function<void(const Element &, bool slow)> done, bool patient) override {
        patience << patient;
        const bool slow = hesitates < 0 || (hesitates > 0 && !patient && hesitates--);
        QMetaObject::invokeMethod(this, [this, done, slow] { done(slow ? Element() : holds ? holds() : holder, slow); }, Qt::QueuedConnection);
    }
    // What a page has out of view, for who asks, and what lies over what is clicked.
    QList<Element> beyond;
    std::optional<QString> over;
    // What an open menu has at a place that is no element's.
    std::function<std::optional<Element>(const QPoint &)> menu;
    // What the app does with a request to scroll to an element, or to give it the
    // keyboard, and what the fields hold by then. Without these it does nothing.
    std::function<Element(const Element &)> brings, enters, holdsNow;
    QStringList asked;
    void bring(const Element &element, const Window &, std::function<void(const Element &)> done) override {
        asked << "bring " + element.name;
        QMetaObject::invokeMethod(this, [this, element, done] { done(brings ? brings(element) : Element()); }, Qt::QueuedConnection);
    }
    void enter(const Element &element, const Window &, std::function<void(const Element &)> done) override {
        asked << "enter " + element.name;
        QMetaObject::invokeMethod(this, [this, element, done] { done(enters ? enters(element) : Element()); }, Qt::QueuedConnection);
    }
    void again(const QList<Element> &elements, const Window &, std::function<void(const QList<Element> &)> done) override {
        QMetaObject::invokeMethod(this, [this, elements, done] {
            QList<Element> now;
            for (const Element &element : elements)
                now << (holdsNow ? holdsNow(element) : Element());
            done(now);
        }, Qt::QueuedConnection);
    }
    // What there is to read by name at that moment, and whether that is all of it.
    std::function<QList<Element>()> shows;
    bool readsAll = true;
    QStringList readNamesOf;
    void names(const Window &window, std::function<void(const QList<Element> &, bool)> done) override {
        readNamesOf << window.address;
        QMetaObject::invokeMethod(this, [this, done] {
            const QList<Element> now = shows ? shows() : elements;
            done(now, readsAll && !now.isEmpty());
        }, Qt::QueuedConnection);
    }
    // What the tree says is there now, when that is something else.
    Element instead;
    std::function<Element(const QPoint &point, const Element &meant)> finds;

    void look(const Request &request, std::function<void(const Observation &, const QString &)> done) override {
        ++looks;
        requests << request;
        Observation seen = screen ? screen(request) : twoWindows(*desktop);
        if (seen.encoded.isEmpty()) {
            seen.encoded = "a picture";
            seen.mimeType = "image/png";
        }
        if (!elements.isEmpty())
            seen.elements = elements;
        if (!inTurn.isEmpty())
            seen.elements = inTurn.size() > 1 ? inTurn.takeFirst() : inTurn.first();
        if (request.further > 0)
            seen.beyond = beyond;
        QTimer::singleShot(takes, this, [seen, done, fails = fails] { done(fails.isEmpty() ? seen : Observation(), fails); });
    }
    void inspect(const Observation &, const QPoint &point, const Element &element, const Window &, const QList<QRect> &cover, std::function<void(const Inspection &)> done) override {
        Inspection found;
        ++inspected;
        covered = cover;
        // Something that could be letters, for a stand-in that reads. Around the
        // place itself they are in the middle.
        const auto letters = [](const QSize &size, const QPoint &from) {
            QImage picture(size, QImage::Format_RGB32);
            picture.fill(Qt::white);
            for (int letter = 0; letter < 8; ++letter)
                for (int y = 0; y < 12; ++y)
                    for (int x = 0; x < 3; ++x)
                        picture.setPixelColor(from + QPoint(letter * 9 + x, y), Qt::black);
            return picture;
        };
        found.dialog = letters({200, 60}, {40, 20});
        found.crop = letters({320, 90}, {127, 39});
        found.at = {160, 45};
        found.same = looksSame ? looksSame() : same;
        found.over = over;
        if (menu && !element.isValid())
            found.menu = menu(point);
        found.element = finds ? finds(point, element) : instead.isValid() ? instead : element;
        QMetaObject::invokeMethod(this, [found, done] { done(found); }, Qt::QueuedConnection);
    }
};

class FakeApps : public Apps {
public:
    explicit FakeApps(const QString &directory) : Apps({directory}) {}
    QStringList launched;
    bool launch(const App &app, QString *) override {
        launched << app.id;
        return true;
    }
    bool open(const QString &target, QString *) override {
        launched << target;
        return true;
    }
    // By the name that was asked for.
    QHash<QString, QStringList> files;
    QStringList filesCalled(const QString &name) const override { return files.value(name); }
    // Never the real ones: those would lock the screen of whoever runs this.
    std::function<void()> locks;
    bool use(Tool tool, QString *) override {
        launched << (tool == LockScreen ? "lock" : "screenshot");
        if (tool == LockScreen && locks)
            locks();
        return true;
    }
};

// Everything there is, put together as main() does. Only what reaches the outside
// is pretended; whether the AI is as well is up to its providers.
template <typename TheProviders> struct DeskWith {
    QTemporaryDir directory;
    FakeHyprland desktop;
    QStringList log;
    Settings settings{directory.path() + "/settings.json"};
    FakeSecrets secrets;
    TheProviders providers{&settings, &secrets};
    Hyprland hyprland{desktop.directory.path()};
    FakeEyes eyes{&hyprland, &desktop};
    // The mouse and keyboard, for when those have to do more than be written down.
    std::function<std::unique_ptr<Input>()> input = [this] { return std::make_unique<FakeInput>(&desktop, &log); };
    Hands hands{[this] { return input(); }, desktop.directory.path()};
    Takeover takeover{&hyprland};
    FakeApps apps{directory.path()};
    Reader reader{directory.path() + "/tesseract"}; // Which isn't there, unless reads() puts it there.
    FakeMicrophone microphone;
    Voice voice{&microphone, directory.path() + "/transcribe", FakeMicrophone::detect};
    // Only what a test puts there can be used, so nothing is heard.
    Speaker speaker{{{}, directory.path() + "/espeak", directory.path() + "/player", {}, directory.path() + "/codex"}};
    History history{directory.path() + "/history.jsonl"};
    DebugLog debugLog{directory.path() + "/debug"};
    QString logged() const {
        QFile file(debugLog.path());
        return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
    }
    Learned learned{directory.path() + "/learned.json"};
    Binds binds{&hyprland};
    Recorder recorder{directory.path() + "/record", 3000}; // Which isn't there, unless records() puts it there.
    // The small model that is asked first, once a test picks it with weighs().
    FakeDecider small;
    Decider decider{&settings, &secrets, small.places()};
    void weighs(const QMap<QString, QString> &picks, double chance = 0.98) {
        small.picks(picks, chance);
        settings.setDecides("gemini");
        decider.setKey("made-up-key");
    }
    // Whether bash waits for a key in the terminal.
    bool atBashPrompt = false;
    // The shell that is busy there.
    Foreground::Shell shell;
    Assistant assistant;

    explicit DeskWith(int answerWithin = 45, bool talks = false, int forgottenAfter = 300000, int talkingFor = 20000, int stillLooking = 45000)
        : assistant([&] {
              Assistant::Parts parts{&settings, &providers, &hyprland, &eyes, &hands, &takeover, &apps, &reader, &voice, &history, &learned, &binds, &speaker};
              parts.answerWithin = answerWithin;
              parts.forgottenAfter = forgottenAfter;
              parts.talkingFor = talkingFor;
              parts.stillLooking = stillLooking;
              parts.nothingMoves = 1500;
              parts.atBashPrompt = [this](qint64) { return atBashPrompt; };
              parts.busyIn = [this](qint64) { return shell; };
              parts.lookEvery = 20;
              parts.debug = &debugLog;
              parts.recorder = &recorder;
              parts.decider = &decider;
              return parts;
          }()) {
        speaker.follow(&settings);
        settings.setProvider("ollama");
        settings.setSpeed("fast");
        settings.setTalking("held");
        // What there is to test besides that is for either: see the strip for "bar".
        settings.setPresentation("compact");
        if (talks)
            hears("send that mail");
        hyprland.follow();
    }
    // What this PC makes of the next thing that is said.
    void hears(const QByteArray &text) { program(directory, "transcribe", "sleep 0.05\necho '" + text + "'\n"); }
    // Listens all the time from now on, with something else to show it.
    void listens() {
        settings.setTalking("always");
        hears("");
        assistant.setIndicated(true);
        assistant.listen(true);
    }
    // Something is said to the open microphone, and it is quiet for long enough.
    void says(const QByteArray &text) {
        hears(text);
        microphone.play(FakeMicrophone::hiss(0.2) + FakeMicrophone::voice(1) + FakeMicrophone::hiss(0.32));
        QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
        microphone.play(FakeMicrophone::hiss(1.6));
    }
    // The same with a Voxtype that has its model loaded while they talk, so it knows what
    // they have said so far. They stop talking at saysAll().
    void saysSoFar(const QByteArray &text) {
        loads(text);
        settings.setTalking("always");
        assistant.setIndicated(true);
        voice.cancel();
        if (assistant.listening())
            voice.start(Voice::Always);
        else
            assistant.listen(true);
        QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
        QFile::remove(directory.path() + "/ready");
        microphone.play(FakeMicrophone::hiss(0.2) + FakeMicrophone::voice(0.8));
        QTRY_VERIFY(QFile::exists(directory.path() + "/ready"));
        QTest::qWait(50);
        QFile::remove(directory.path() + "/answered");
        microphone.play(FakeMicrophone::voice(0.4));
        QTRY_VERIFY(QFile::exists(directory.path() + "/answered"));
        QTest::qWait(100);
    }
    // And they talk on, so this is what they have said by now.
    void saysMore(const QByteArray &text) {
        loads(text);
        QFile::remove(directory.path() + "/answered");
        microphone.play(FakeMicrophone::voice(1));
        QTRY_VERIFY(QFile::exists(directory.path() + "/answered"));
        QTest::qWait(100);
    }
    void saysAll(const QByteArray &text) {
        loads(text);
        microphone.play(FakeMicrophone::voice(0.4) + FakeMicrophone::hiss(0.32));
        QTRY_VERIFY(voice.findChildren<QProcess *>().isEmpty());
        microphone.play(FakeMicrophone::hiss(1.6));
    }
    void loads(const QByteArray &text) {
        QFile file(directory.path() + "/said");
        if (file.open(QIODevice::WriteOnly))
            file.write("{\"ok\":true,\"text\":\"" + text + "\"}\n");
        Voice::cards = {directory.path() + "/card"};
        program(directory, "transcribe", "case \"$*\" in *whisper.language) echo en,nl ;; *engine) echo whisper ;; *transcribe-worker*) exec 7>card; echo READY; touch ready\n"
                                         "head -c 4 > count.$$; [ -s count.$$ ] || exit; head -c $((4 * $(od -An -tu4 count.$$))) > /dev/null; cat said; touch answered ;;\n"
                                         "*) sed 's/.*\"text\":\"//; s/\"}$//' said ;; esac\n");
    }
    // Something that records the screen, as far as anybody can tell.
    void records() {
        program(directory, "record", "case \"$*\" in --status) [ -e recording ]; exit $? ;; --stop-recording) rm recording; echo film > film.mp4; echo \"$PWD/film.mp4\" ;; *) echo \"$*\" > recording ;; esac\n");
        binds.add(recorder.offers());
    }
    QString recording() const {
        QFile file(directory.path() + "/recording");
        return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()).trimmed() : QString();
    }
    // Gives answers aloud from now on; each takes as long as asked for.
    void speaks(const QByteArray &seconds = "0.05") {
        // For a player it is a sound file, as short and quiet as they get.
        program(directory, "espeak", "cat >> spoken\n[ \"$1\" = --stdout ] && printf 'RIFF\\0\\0\\0\\0WAVEfmt \\020\\0\\0\\0\\1\\0\\1\\0\\042\\126\\0\\0\\104\\254\\0\\0\\2\\0\\020\\0data\\0\\0\\0\\0\\0\\0'\nexec sleep " + seconds + "\n");
        speaker.lookAgain();
    }
    QString spoken() const {
        QFile file(directory.path() + "/spoken");
        return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()).trimmed() : QString();
    }

    static Element button(const QString &name, const QString &role = "button") {
        Element element;
        element.id = 1;
        element.role = role;
        element.name = name;
        element.box = QRect(1100, 600, 80, 40);
        return element;
    }
    static Element field(const QString &name, bool password = false) {
        Element element = button(name, password ? "password field" : "text field");
        element.editable = element.focused = true;
        element.password = password;
        return element;
    }
    // Talks for as long as the clip takes.
    void talk() {
        assistant.startListening();
        microphone.say();
    }
    void terminal() { desktop.answers["j/clients"].replace("\"class\":\"browser\"", "\"class\":\"foot\""); }
    void install(const QByteArray &name) {
        QFile file(directory.path() + '/' + name.toLower() + ".desktop");
        if (file.open(QIODevice::WriteOnly))
            file.write("[Desktop Entry]\nType=Application\nName=" + name + "\nExec=true\n");
    }
    // A stand-in for tesseract that finds these words in any picture, at the very
    // place, or as far to the right of it and below it as is said, in letters.
    struct Written {
        QByteArray word;
        double right = 0, below = 0;
    };
    void reads(const QByteArray &words) {
        QList<Written> written;
        for (const QByteArray &word : QByteArray(words).replace("\\n", " ").simplified().split(' '))
            written << Written{word};
        reads(written, words);
    }
    void reads(const QList<Written> &written, const QByteArray &words = {}) {
        QByteArray table = "level\\n", all;
        for (const Written &one : written) {
            table += "5\\t1\\t1\\t1\\t1\\t1\\t$((w / 2 + " + QByteArray::number(int(one.right * 30 - one.word.size() * 8)) + "))\\t$((h / 2 + " + QByteArray::number(int(one.below * 30 - 11))
                + "))\\t" + QByteArray::number(one.word.size() * 16) + "\\t22\\t95\\t" + one.word + "\\n";
            all += one.word + "\\n";
        }
        program(directory, "tesseract", "[ \"$1\" = --list-langs ] && echo eng && exit\nread -r magic; read -r w h; cat >/dev/null\n"
                                        "case \"$*\" in *tsv*) printf \"" + table + "\";; *) printf '" + (words.isEmpty() ? all : words) + "';; esac\n");
    }
    bool pressed() const { return log.contains("left down"); }
    void user(const QByteArray &what) { desktop.tell("custom>>omargo:" + what); }
};

// With an AI that says what a test has it say.
struct Desk : DeskWith<FakeProviders> {
    using DeskWith::DeskWith;
    FakeEngine &ai = providers.fake;
};

// The same with Codex behind it, a plan and these models.
struct PlanProviders : FakeProviders {
    struct Lasting : FakeEngine {
        inline static bool lasts = true;
        bool goOnWith(const Choice &) override { return lasts; }
    };
    static ProviderPlaces places() {
        ProviderPlaces places = nowhere();
        places.engine = [](const ProviderPlaces::Recipe &) { return new Lasting; };
        places.codexAccount = [](QObject *context, std::function<void(bool, bool, const QString &)> done) {
            QTimer::singleShot(0, context, [done] { done(true, true, "Plus"); });
        };
        places.codexModels = [](QObject *context, std::function<void(const QList<CodexEngine::Model> &)> done) {
            QTimer::singleShot(0, context, [done] {
                done({{"gpt-6.1-sol", "GPT-6.1 Sol", true, false, "", true, true}, {"gpt-6.2-sol", "GPT-6.2 Sol", true, true, "", true, true},
                      {"gpt-6.2-astra", "GPT-6.2 Astra", true, false, "The strongest.", true, true}, {"gpt-6-terra", "GPT-6 Terra", true, false, "Quick.", false, false}});
            });
        };
        return places;
    }
    PlanProviders(Settings *settings, Secrets *secrets) : FakeProviders(settings, secrets, places()) {}
    // What a change does to an engine is up to the real thing.
    Engine *engine(QString *why) override {
        if (current().value("id") == "codex")
            Providers::engine(why);
        return FakeProviders::engine(why);
    }
};
struct PlanDesk : DeskWith<PlanProviders> {
    FakeEngine &ai = providers.fake;
    PlanDesk() {
        settings.setConsented("codex", true);
        providers.choose("codex");
        [&] { QTRY_VERIFY(!providers.current().value("models").toList().isEmpty()); }();
        // Chosen by the user, so that these don't depend on which one Omargo would start with.
        providers.setModel("codex", "gpt-6.2-sol");
    }
    QString model() const { return providers.current().value("model").toString(); }
};

#define ASKED(desk, text)                     \
    (desk).assistant.ask(text);               \
    QTRY_COMPARE((desk).ai.sent.size(), 1);   \
    QCOMPARE((desk).assistant.state(), QString("thinking"))
