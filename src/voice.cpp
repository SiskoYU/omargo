#include "voice.h"

#include "hearing.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDeadlineTimer>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QLocale>
#include <QMap>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>
#include <QVariantMap>
#include <QtEndian>
#include <QtMath>
#include <algorithm>
#include <array>
#include <csignal>
#include <fcntl.h>
#include <memory>
#include <rnnoise.h>
#include <sys/prctl.h>
#include <unistd.h>
#include <utility>

namespace {

// Speech models are trained on 16000 samples a second, a third of what the
// microphone gives. Everything below counts in frames of 10 ms.
constexpr int rate = 16000, small = rate / 100, third = Voice::frame / small;
constexpr int perSecond = 100;
constexpr int before = 30; // Kept from before the first sound of it: a soft "h".
constexpr int after = 20;
constexpr int fewWords = rate * 5 / 2; // Samples. Shorter than this doesn't tell what language it is in.
constexpr int guessAfter = 30; // Then the text is worked out already.
constexpr int soonAfter = 20; // The same with the model loaded, when it costs next to nothing.
constexpr int lookEvery = perSecond; // Of speech, to hear what they have said so far.
// Of what they have said by then: each look goes over all of it, and loads the model again.
constexpr int lookAgain = 6;
// In milliseconds, for that. Without a graphics card it isn't. A long story takes longer,
// and comes with more time to do it in.
constexpr int quickEnough = 700, slowestLook = 1500, ofWhatWasSaid = 8;
constexpr int shortest = 10; // Less speech than that is a cough, or a key.
// In minutes, for a graphics card that had no room. Each time it still hasn't it is twice as
// long, for finding that out costs them seconds.
constexpr int firstRest = 5, longestRest = 60;
// Of two slow ones in a row it isn't the card that is still getting ready after an update.
constexpr int slowEnough = 2;
// About as good as Whisper Small, and on the processor eight times as quick: 0.6 seconds for a
// sentence. It knows these languages, hears by itself which, and can't be told anything beforehand.
const QString parakeet = QStringLiteral("parakeet-tdt-0.6b-v3-Q8_0.gguf");
// What Omarchy has of its own, see Hearing. On the processor as well, twice as quick as that one
// and with fewer mistakes. It can only be told the language.
const QString omarchysOwn = QStringLiteral("omarchy");
const QStringList parakeetKnows{"bg", "hr", "cs", "da", "nl", "en", "et", "fi", "fr", "de", "el", "hu", "it", "lv", "lt", "mt", "pl", "pt", "ro", "sk", "sl", "es", "sv", "ru", "uk"};
// Samples. It loses words at the very beginning and end, and with some quiet around them it
// doesn't: one in nine was wrong without, and one in fifteen with.
constexpr int quietAround = rate * 3 / 10;
constexpr int longestHeld = 120 * perSecond, longest = 60 * perSecond;
// In milliseconds. The longest is also for a text that isn't there yet: until
// then nobody knows whether they are in the middle of a sentence.
constexpr int usualPatience = 800, longestPatience = 1800;
// Each transcriber loads the whole speech model. One may still be at work on what was said
// before; with more of them, for who talks in short sentences, each takes longer.
constexpr int atOnce = 2;

qreal loudness(const qint16 *samples, int count) {
    qreal sum = 0;
    for (int i = 0; i < count; ++i)
        sum += qreal(samples[i]) * samples[i];
    return std::sqrt(sum / count) / 32768;
}

// RNNoise is trained to tell a voice from everything else, a keyboard and a fan
// included. One of them follows one microphone.
Voice::Detector rnnoise() {
    const std::shared_ptr<DenoiseState> state(rnnoise_create(nullptr), rnnoise_destroy);
    return [state](const qint16 *samples) {
        std::array<float, Voice::frame> in, out;
        std::copy_n(samples, Voice::frame, in.begin());
        return rnnoise_process_frame(state.get(), out.data(), in.data());
    };
}

// Keeps every third sample, after taking out what is too high for that.
class Thinner {
public:
    void add(const qint16 *samples, QList<qint16> &to) {
        static const std::array<float, taps> weights = [] {
            std::array<float, taps> all;
            float sum = 0;
            for (int i = 0; i < taps; ++i) {
                const double x = i - (taps - 1) / 2., cut = 7000. / Microphone::rate;
                const double wave = x == 0 ? 2 * cut : qSin(2 * M_PI * cut * x) / (M_PI * x);
                sum += all[i] = wave * (0.54 - 0.46 * qCos(2 * M_PI * i / (taps - 1)));
            }
            for (float &weight : all)
                weight /= sum;
            return all;
        }();
        std::array<float, taps - 1 + Voice::frame> all;
        std::copy(m_last.begin(), m_last.end(), all.begin());
        std::copy_n(samples, Voice::frame, all.begin() + taps - 1);
        for (int at = 0; at < Voice::frame; at += third) {
            float sum = 0;
            for (int i = 0; i < taps; ++i)
                sum += weights[i] * all[at + i];
            to << qint16(qBound(-32768.f, sum, 32767.f));
        }
        std::copy_n(all.end() - (taps - 1), taps - 1, m_last.begin());
    }

private:
    static constexpr int taps = 47;
    std::array<float, taps - 1> m_last{};
};

QByteArray wav(const QList<qint16> &samples) {
    const quint32 size = samples.size() * 2;
    QByteArray file(44 + size, Qt::Uninitialized);
    char *to = file.data();
    const auto text = [&to](const char *value) { to = std::copy_n(value, 4, to); };
    const auto number = [&to](auto value) {
        qToLittleEndian(value, to);
        to += sizeof value;
    };
    text("RIFF");
    number(quint32(36 + size));
    text("WAVE");
    text("fmt ");
    number(quint32(16));
    number(quint16(1)); // Plain samples,
    number(quint16(1)); // one channel,
    number(quint32(rate));
    number(quint32(rate * 2));
    number(quint16(2));
    number(quint16(16)); // 16 bits each.
    text("data");
    number(size);
    qToLittleEndian<qint16>(samples.constData(), samples.size(), to);
    return file;
}

// voxtype says what it is doing before it says what it heard, and Whisper
// describes sounds that aren't speech: [BLANK_AUDIO], (music), *sighs*, ♪.
// Brackets around digits stay, since that is how it writes a phone number.
QString spoken(const QByteArray &output) {
    static const QRegularExpression progress(
        "^(Loading audio file: .*|Audio format: .*|Processing \\d+ samples .*)$", QRegularExpression::MultilineOption);
    static const QRegularExpression noise("\\[[^\\]]*\\]|\\([^()\\d]*\\)|\\*[^*]*\\*|[♪♫]",
                                          QRegularExpression::UseUnicodePropertiesOption);
    const QString text = QString::fromUtf8(output).remove(progress).remove(noise).simplified();
    // Without a single letter or digit it is only the punctuation around a tag.
    const bool said = std::any_of(text.cbegin(), text.cend(), [](QChar c) { return c.isLetterOrNumber(); });
    return said ? text : QString();
}

// What Whisper makes of a hum or a chair, from the films it learned from. Of
// subtitles only what credits say: "subtitles off" is something to do.
bool isMadeUp(const QString &text) {
    static const QRegularExpression known("^\\W*((thank you|thanks)( so much| very much)?( for (watching|listening))?|you|bye([ -]bye)?"
                                          "|((sub|onder|unter)tit(el|le)\\w*|sous-titr\\w*|sottotitoli|subtítulos)(\\W+(\\w+\\W+)?(by|door|von|vom|des|der|par|di|a cura|por|von der|ingediend)\\b.*|.*\\b(19|20)\\d\\d)?"
                                          "|.*\\bamara\\.org\\b.*|tv gelderland.*)\\W*$",
                                          QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    return known.match(text).hasMatch();
}

} // namespace

struct Voice::Private {
    // Something that was said, on its way to being text.
    struct Clip {
        QList<qint16> samples;
        qint64 began = 0;
        bool alone = true;
        QProcess *process = nullptr;
        QString text, trouble;
        bool closed = false, done = false, waits = false; // For another one to be done.
        bool withoutCard = false; // The graphics card had no room for it, or there is none.
        bool byParakeet = false;
        bool byOmarchys = false;
        QString told; // The language that one was told, if any.
        bool failedThere = false; // On the card, a moment ago.
        bool staysHere = false; // As in Said.
        int turn = 0;
        qint64 ended = 0;
        int last = 0; // The frame of that.
        int written = -1; // As in Pause.
        QList<Pause> pauses; // Before this one.
        int voiced = 0; // How much was said since; a little is only a breath.
        int patience = usualPatience;
        bool loaded = false; // Written down by a Worker,
        bool byItself = false; // which couldn't, so the usual way it is.
        bool onCard = false; // Whether it is was looked at.
        QElapsedTimer sinceGiven;
    };
    // Voxtype with the speech model loaded already, which takes longer than writing down a
    // sentence does. This is how it does its own dictation. It writes down one thing and
    // ends, so there is one from the moment somebody begins to talk, and none while it is
    // quiet: the model takes room on the graphics card.
    struct Worker {
        QProcess *process = nullptr;
        QStringList told; // The language and what to expect, which it has to know beforehand.
        bool ready = false;
        bool isOmarchys = false; // Not Voxtype, but the other one that works like this.
    };

    Private(Voice *voice, Microphone *microphone) : q(voice), microphone(microphone) {}

    void hear(const QList<qint16> &samples);
    void frame(const qint16 *samples);
    void forget();
    Clip *cut();
    void close(bool andListening = false);
    int atWork() const; // How many transcribers.
    // One that is ready to begin, with what it has to write down.
    struct Work {
        QProcess *process = nullptr;
        QFile sound;
        void start(const QString &program, const QStringList &arguments) {
            process->start(program, arguments + QStringList{"transcribe", QString("/proc/self/fd/%1").arg(sound.handle())});
        }
    };
    std::unique_ptr<Work> workOn(const QByteArray &sound, bool withoutCard = false);
    QProcess *childProcess(int descriptor = -1);
    QStringList toldAbout(bool few) const;
    QStringList toldOmarchys(bool few) const;
    QStringList onThisPc() const;
    QStringList byOwnModel() const;
    void load();
    void loadOmarchys(const QStringList &told);
    static QString omarchysCommand() { return omarchysProgram.isEmpty() ? QCoreApplication::applicationFilePath() : omarchysProgram; }
    void listenTo(QProcess *process); // For when it is ready, or is gone before it has anything.
    void unload();
    bool give(Clip *clip);
    static void tell(QProcess *process, const qint16 *samples, qsizetype count);
    void lookAhead();
    void lookedAhead();
    void transcribe(Clip *clip);
    bool write(Clip *clip); // By a Voxtype of its own. Whether there was room for it.
    void transcribed(Clip *clip);
    void wroteDown(Clip *clip);
    void goOn(); // With what had to wait.
    void deliver();
    void drop(Clip *clip);
    static void end(QProcess *process);
    void openAgain();
    void askLanguages();
    void askModels();
    // Of Whisper. Empty when it is up to Voxtype.
    QString ownModel() const { return modelIsHere && model != parakeet && model != omarchysOwn ? model : QString(); }
    enum By { Voxtype, Parakeet, Omarchys };
    // What writes it down. One that needs no card is there because it was chosen, or as a
    // stand-in for a Whisper that would have to do without the card. Omarchy's own also does it
    // when there is no Voxtype. Neither knows every language, and for one that it doesn't know
    // it writes something all the same, so as a stand-in it has to be known what is spoken.
    By goesBy(bool withoutCard) const {
        const QStringList spoken = language.isEmpty() ? languages : QStringList(language);
        const bool any = spoken.isEmpty() || spoken == QStringList("auto");
        const auto all = [&](bool (*knows)(const QString &)) { return std::all_of(spoken.begin(), spoken.end(), knows); };
        const auto may = [&](const QString &which, bool (*knows)(const QString &)) { return model == which ? any || all(knows) : withoutCard && !model.isEmpty() && !any && all(knows); };
        if (omarchysIsHere && ((!omarchysFails && model != parakeet && may(omarchysOwn, &Hearing::knows)) || !hasVoxtype()))
            return Omarchys;
        return parakeetIsHere && !parakeetFails && may(parakeet, [](const QString &one) { return parakeetKnows.contains(one.section('-', 0, 0)); }) ? Parakeet : Voxtype;
    }
    By goesBy() const { return goesBy(!mayUseCard() || cardless); }
    bool goesByParakeet() const { return goesBy() == Parakeet; }
    bool goesByOmarchys() const { return goesBy() == Omarchys; }
    // Whether to go by the language of the time before. Between a few languages
    // English is what it hears by itself, and told that it is English it makes that
    // of the others too.
    bool isWorthTelling(const QString &code) const { return languages == QStringList("auto") || (languages.contains(code) && code != "en"); }
    void endListening();
    void fail(const QString &message);
    void setLevel(qreal level);
    void setSpeaking(bool speaking);
    void setObstacle(const QString &obstacle);
    // In frames, of what would be written down if they stopped now.
    int from() const { return std::max(0, first - before); }
    int to() const { return std::min(frames, last + after); }
    bool isFew() const { return (last + after - from()) * small < fewWords; }
    bool hasVoxtype() const { return !QStandardPaths::findExecutable(transcriberProgram).isEmpty(); }
    bool canWrite() const { return hasVoxtype() || (omarchysIsHere && (language.isEmpty() || Hearing::knows(language))); }

    Voice *q;
    Microphone *microphone;
    QString transcriberProgram, language, expected;
    QStringList languages; // Those the user told Voxtype about, or "auto".
    Detector given, detector;
    std::function<int(const QString &)> patience;
    std::function<bool()> mayOpen;
    std::function<QStringList()> names;
    std::function<bool(const Said &)> meanwhile;
    std::function<bool()> busy;
    bool loads = false; // This Voxtype can be asked to load the model beforehand.
    // Which way is quickest differs from one computer to the next. There are too many kinds to
    // know them all, so what comes of it is what counts. A full card, or one that doesn't work
    // with this, is left alone for a while. And what is loaded beforehand goes over half a minute
    // each time, however short it was, where Voxtype leaves out the silence of what it gets as a
    // file. A good card doesn't notice. A processor is three times as long at it.
    QDeadlineTimer cardRests;
    int restsFor = 0; // In minutes.
    int slow = 0, tookLoaded = 0; // How many in a row, and the last one in milliseconds.
    bool compared = false;
    QDeadlineTimer fromFile; // Until when. What made the card slow may have been a game.
    bool suspect = false; // It broke down while it loaded. Whether that is the card shows in the next one.
    int longEnough(const Clip &clip) const;
    bool goesFromFile() const { return !fromFile.hasExpired(); }
    bool mayUseCard() const { return cardRests.hasExpired(); }
    void cardFailed();
    void timed(const Clip &clip, int took, bool loaded);
    static bool lacksCard(const QProcess &process);
    bool isBetterFromFile(const QProcess &process);
    QString model, modelTrouble;
    bool modelIsHere = false, modelIsKnown = false;
    bool parakeetIsHere = false;
    bool parakeetFails = false; // This Voxtype can't run it, or it broke down.
    bool omarchysIsHere = Voice::omarchys.areHere(), omarchysFails = false;
    bool omarchysIsBroken = false; // It can't even begin.
    bool cardless = false;
    QProcess *fetches = nullptr;
    Worker worker;
    Clip *early = nullptr; // What was said so far, for meanwhile only.
    bool goesOnLooking = true, quick = true;
    int looked = 0; // How much speech there was at the last look.
    int turn = 0; // As in Said.
    bool soundWillDo = false, wasAvailable = false;

    Mode mode = Held;
    Thinner thinner;
    QList<qint16> waiting; // From the microphone, less than a frame.
    QList<qint16> samples; // Of what is being said, or just before it.
    int frames = 0; // In samples.
    int first = -1, last = -1, voiced = 0; // Of the frames with speech in them.
    QList<Pause> pauses; // In what is being said.
    quint32 lately = 0; // The last ten frames, a bit for each with speech.
    int silent = 0; // Without any sound at all, in frames.
    bool begun = false, anything = false;
    int played = -1; // The last frame in which something else could be heard.
    bool staysHere = false; // As in Said.
    int losses = 0;
    QTimer silence, limit, again;
    QList<Clip *> clips; // In the order they were said; only the last can be open.
};

qint64 Voice::now() { return QDateTime::currentMSecsSinceEpoch(); }

Voice::Voice(Microphone *microphone, const QString &transcriber, const Detector &detector, QObject *parent)
    : QObject(parent), d(new Private(this, microphone)) {
    d->transcriberProgram = transcriber.isEmpty() ? "voxtype" : transcriber;
    d->given = detector;
    d->wasAvailable = available();
    connect(microphone, &Microphone::sound, this, [this](const QList<qint16> &samples) { d->hear(samples); });
    connect(microphone, &Microphone::shared, this, [this](bool elsewhere) {
        // Whoever holds the key down is talking to Omargo.
        if (!m_listening || d->mode == Held)
            return;
        d->forget();
        d->setObstacle(elsewhere ? "taken" : "");
    });
    connect(microphone, &Microphone::lost, this, [this] {
        if (!m_listening)
            return;
        d->forget();
        if (d->mode == Held) {
            d->fail(tr("Omargo couldn't use the microphone. Check that it is connected and try again."));
            return;
        }
        // PipeWire starts again when its settings change, which takes a moment.
        // After that it is a matter of waiting for whoever has to plug it in.
        const bool gone = ++d->losses > 1;
        // Who else records is found out again.
        d->setObstacle(gone ? "gone" : "");
        d->again.start(d->losses < 6 ? 1000 : 4000);
    });
    d->again.setSingleShot(true);
    connect(&d->again, &QTimer::timeout, this, [this] { d->openAgain(); });
    // A microphone that was unplugged gives no more sound, not even silence.
    d->silence.setInterval(1500);
    d->silence.setSingleShot(true);
    connect(&d->silence, &QTimer::timeout, this, [this] {
        if (m_obstacle.isEmpty() && d->mode == Always)
            d->setObstacle("muted");
    });
    d->limit.setSingleShot(true);
    d->limit.setInterval(longestHeld * 10 + 2000);
    connect(&d->limit, &QTimer::timeout, this, &Voice::finish);
}

// Including those cancelled a moment ago. After a SIGKILL the wait is over in
// a few milliseconds, and nothing outlives the app.
Voice::~Voice() {
    d->microphone->disconnect(this);
    d->microphone->close();
    const QList<QProcess *> processes = findChildren<QProcess *>();
    for (QProcess *process : processes) {
        process->disconnect();
        process->kill();
        process->waitForFinished(1000);
    }
    qDeleteAll(d->clips);
    delete d->early;
    delete d;
}

bool Voice::available() const { return d->soundWillDo || d->canWrite(); }

Hearing::Files Voice::omarchys;
QString Voice::omarchysProgram;
std::function<bool(const QString &)> Voice::hasCommand = [](const QString &command) { return !QStandardPaths::findExecutable(command).isEmpty(); };

// Omarchy left Voxtype for a speech recognition of its own after 4.6, and its commands for
// Voxtype went with that.
QVariantMap Voice::advice(const QString &language) {
    const bool omarchysWill = language.isEmpty() || Hearing::knows(language);
    if (hasCommand("omarchy-install-dictation-voxtype"))
        return {{"name", "Voxtype"}, {"command", "omarchy install dictation voxtype"}, {"note", tr("It also becomes the dictation of your desktop.")}};
    if (omarchysWill && hasCommand("omarchy-pkg-add"))
        return {{"name", tr("Omarchy's speech recognition")}, {"command", "omarchy pkg add omarchy-speech"}, {"note", QString()}};
    return {{"name", "Voxtype"}, {"command", QString(hasCommand("omarchy-pkg-aur-add") ? "omarchy pkg aur add voxtype-bin" : "yay -S voxtype-bin") + " && voxtype setup --download"}, {"note", tr("It comes from the AUR.")}};
}

QVariantMap Voice::advice() const {
    QVariantMap how = advice(d->language);
    if (d->omarchysIsHere && !d->canWrite())
        how["problem"] = tr("Omarchy's speech recognition doesn't know %1.").arg(QLocale::languageToString(QLocale::codeToLanguage(d->language)));
    return how;
}

QString Voice::howToGetIt() const {
    const QVariantMap how = advice();
    if (const QString problem = how["problem"].toString(); !problem.isEmpty())
        return problem + ' ' + tr("%1 does, and this installs it: %2").arg(how["name"].toString(), how["command"].toString());
    return tr("To talk to Omargo, first install %1: %2").arg(how["name"].toString(), how["command"].toString());
}

QString Voice::missing() const { return available() ? QString() : howToGetIt(); }

QString Voice::recognizer() const {
    if (!d->canWrite())
        return {};
    const Private::By by = d->goesBy();
    return by == Private::Omarchys ? QStringLiteral("omarchy") : by == Private::Parakeet ? QStringLiteral("parakeet") : QStringLiteral("voxtype");
}

bool Voice::hasVoxtype() const { return d->hasVoxtype(); }

bool Voice::hasRecognizer() const { return d->hasVoxtype() || d->omarchysIsHere; }

// It may have been installed, or taken away, since.
void Voice::lookAgain(bool mended) {
    const bool was = std::exchange(d->omarchysIsHere, omarchys.areHere()) && !mended;
    d->omarchysFails = d->omarchysFails && was;
    d->omarchysIsBroken = d->omarchysIsBroken && was;
    setSoundWillDo(d->soundWillDo);
    emit modelChanged();
}

void Voice::setSoundWillDo(bool will) {
    if (std::exchange(d->soundWillDo, will) != will) {
        // What is being said now began before this, and what is on its way was over by then.
        if (d->first < 0)
            d->forget();
        else
            d->staysHere = true;
        for (Private::Clip *clip : std::as_const(d->clips))
            clip->staysHere = clip->staysHere || !will;
    }
    if (const bool now = available(); now != d->wasAvailable) {
        d->wasAvailable = now;
        emit availableChanged();
        // Without the sound for the AI there has to be a text, and nothing here
        // that makes it.
        if (!now && m_listening)
            d->fail(missing());
    }
}

void Voice::setPatience(const std::function<int(const QString &)> &patience) { d->patience = patience; }

void Voice::hurry(const QString &text, int patience) {
    // They may have gone on in the meantime, or are heard already.
    if (Private::Clip *last = d->clips.isEmpty() ? nullptr : d->clips.last(); last && last->done && !last->closed && last->text == text)
        last->patience = std::min(last->patience, patience);
}

void Voice::setMayOpen(const std::function<bool()> &mayOpen) { d->mayOpen = mayOpen; }

void Voice::setMeanwhile(const std::function<bool(const Said &)> &meanwhile, const std::function<bool()> &busy) {
    d->meanwhile = meanwhile;
    d->busy = busy;
}

void Voice::setNames(const std::function<QStringList()> &names) { d->names = names; }

bool Voice::withoutEcho() const { return d->microphone->withoutEcho(); }

static QString codeOnly(const QString &code) {
    static const QRegularExpression aCode("^[a-z]{2,3}$");
    return aCode.match(code).hasMatch() ? code : QString();
}

void Voice::setLanguage(const QString &code) {
    if (std::exchange(d->language, codeOnly(code)) == codeOnly(code))
        return;
    // Without Voxtype not every language can be written down.
    setSoundWillDo(d->soundWillDo);
    emit modelChanged();
}

void Voice::expectLanguage(const QString &code) { d->expected = codeOnly(code); }

QString Voice::expectedLanguage() const { return d->expected; }

QVariantList Voice::models() {
    const auto one = [](const char *id, const char *name, const char *size, const QString &note) { return QVariantMap{{"id", id}, {"name", name}, {"size", size}, {"note", note.arg(size)}}; };
    QVariantList all;
    // There is no way to get this one apart from the Omarchy that has it.
    if (omarchys.areHere())
        all << QVariantMap{{"id", omarchysOwn}, {"name", "Omarchy"}, {"size", QString()}, {"note", tr("Quick without a graphics card, 14 languages")}};
    return all + QVariantList{one("small", "Whisper Small", "488 MB", tr("Fewer mistakes, %1")), one("large-v3-turbo", "Whisper Large v3 Turbo", "1.6 GB", tr("For a fast graphics card, %1")),
            one(qUtf8Printable(parakeet), "Parakeet v3", "740 MB", tr("Quick without a graphics card, %1"))};
}

void Voice::setModel(const QString &name) {
    const QVariantList all = models();
    const bool known = std::any_of(all.begin(), all.end(), [&](const QVariant &one) { return one.toMap().value("id") == name; });
    if (d->model == (known ? name : QString()))
        return;
    d->model = known ? name : QString();
    // A smaller one may fit, and be quick enough.
    tryCardAgain();
    d->omarchysIsHere = omarchys.areHere();
    d->modelIsHere = d->modelIsKnown = false;
    d->modelTrouble.clear();
    if (d->fetches)
        Private::end(std::exchange(d->fetches, nullptr));
    d->askModels();
    emit modelChanged();
}

QString Voice::modelState() const {
    return d->model.isEmpty() ? QString() : d->fetches ? "fetching" : !d->modelIsKnown ? QString() : d->modelIsHere ? "here" : "missing";
}

QString Voice::modelTrouble() const {
    return d->omarchysIsBroken && !d->hasVoxtype() ? tr("Omarchy's speech recognition is on this PC, but doesn't start. An update of your PC may help, or install Voxtype: it does the same.") : d->modelTrouble;
}

void Voice::fetchModel() {
    if (d->model.isEmpty() || d->model == omarchysOwn || d->fetches || !d->hasVoxtype())
        return;
    QProcess *process = d->fetches = d->childProcess();
    d->modelTrouble.clear();
    const auto ended = [this, process](bool ok) {
        if (d->fetches != process)
            return;
        d->fetches = nullptr;
        process->deleteLater();
        if (!ok)
            d->modelTrouble = tr("Voxtype couldn't download it. Is this PC online, and is there room on the disk?");
        d->askModels();
        emit modelChanged();
    };
    connect(process, &QProcess::finished, this, [ended](int code, QProcess::ExitStatus status) { ended(code == 0 && status == QProcess::NormalExit); });
    connect(process, &QProcess::errorOccurred, this, [ended](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            ended(false);
    });
    // It keeps to itself how far it is, and nobody reads that here.
    process->setStandardOutputFile(QProcess::nullDevice());
    process->setStandardErrorFile(QProcess::nullDevice());
    process->start(d->transcriberProgram, {"setup", "--download", "--model", d->model, "--no-post-install", "--quiet"});
    emit modelChanged();
}

// The user may have taken it away again, or Voxtype keeps it elsewhere by now.
void Voice::Private::askModels() {
    if (model == omarchysOwn)
        modelIsKnown = modelIsHere = true;
    if (model.isEmpty() || !hasVoxtype())
        return;
    QProcess *process = new QProcess(q);
    connect(process, &QProcess::finished, q, [this, process, which = model](int code) {
        const QJsonObject engines = QJsonDocument::fromJson(process->readAllStandardOutput()).object().value("engines").toObject();
        process->deleteLater();
        if (which != model)
            return;
        const auto has = [&](const char *engine, const QString &name) {
            const QJsonArray all = engines.value(QLatin1String(engine)).toObject().value("models").toArray();
            return code == 0 && std::any_of(all.begin(), all.end(), [&](const QJsonValue &one) { return one["name"] == name && one["installed"].toBool(); });
        };
        parakeetIsHere = has("parakeet", parakeet);
        const bool here = which == omarchysOwn || (which == parakeet ? parakeetIsHere : has("whisper", which));
        if (std::exchange(modelIsKnown, true) && here == modelIsHere)
            return;
        modelIsHere = here;
        // The engine it has for everything may be one that can't be loaded beforehand.
        loads = loads || !ownModel().isEmpty();
        emit q->modelChanged();
    });
    connect(process, &QProcess::errorOccurred, process, &QObject::deleteLater);
    process->start(transcriberProgram, {"info", "models", "--json"});
}

QVariantList Voice::languages() {
    QMap<QString, QVariant> byName;
    for (const char *code : {"ar", "bg", "ca", "cs", "da", "de", "el", "en", "es", "et", "fa", "fi", "fr",
                             "he", "hi", "hr", "hu", "id", "it", "ja", "ko", "lt", "lv", "nl", "no", "pl",
                             "pt", "ro", "ru", "sk", "sl", "sr", "sv", "th", "tr", "uk", "vi", "zh"}) {
        const QString id = QString::fromLatin1(code), name = QLocale::languageToString(QLocale::codeToLanguage(id));
        QString own = QLocale(id).nativeLanguageName();
        // "American English" says too much here.
        if (own == name || id == "en")
            own.clear();
        byName.insert(name, QVariantMap{{"id", id}, {"name", name}, {"note", own}});
    }
    return byName.values();
}

bool Voice::writes() const { return d->canWrite(); }

void Voice::start(Mode mode, bool goesOn) {
    if (m_listening && d->mode == mode)
        return;
    // Whoever starts talking again no longer cares about what came before.
    cancel();
    d->omarchysIsHere = omarchys.areHere();
    setSoundWillDo(d->soundWillDo);
    if (!d->wasAvailable) {
        emit failed(missing());
        return;
    }
    d->mode = mode;
    d->thinner = {};
    d->detector = d->given ? d->given : rnnoise();
    d->anything = false;
    d->silent = d->losses = 0;
    d->forget();
    m_listening = true;
    if (!goesOn || d->languages.isEmpty())
        d->askLanguages();
    d->silence.start();
    if (mode == Held)
        d->limit.start();
    d->microphone->open(goesOn);
    emit listeningChanged();
}

// Every language in the world is too many to guess from: "no, CNN" came out in
// Portuguese after an answer that had looked like that.
void Voice::Private::askLanguages() {
    quick = true;
    if (!hasVoxtype()) {
        languages.clear();
        loads = false;
        return;
    }
    QProcess *process = new QProcess(q);
    connect(process, &QProcess::finished, q, [this, process](int code) {
        static const QRegularExpression between("[\\s,]+");
        if (code == 0)
            languages = QString::fromUtf8(process->readAllStandardOutput()).split(between, Qt::SkipEmptyParts);
        process->deleteLater();
    });
    connect(process, &QProcess::errorOccurred, process, &QObject::deleteLater);
    process->start(transcriberProgram, {"config", "get", "whisper.language"});
    // The other engines it has can't be loaded beforehand.
    QProcess *engine = new QProcess(q);
    loads = false;
    connect(engine, &QProcess::finished, q, [this, engine](int code) {
        loads = !ownModel().isEmpty() || (code == 0 && engine->readAllStandardOutput().trimmed() == "whisper");
        engine->deleteLater();
    });
    connect(engine, &QProcess::errorOccurred, engine, &QObject::deleteLater);
    engine->start(transcriberProgram, {"config", "get", "engine"});
    askModels();
}

void Voice::finish() {
    if (!m_listening)
        return;
    d->microphone->close();
    const bool said = d->voiced >= shortest;
    if (said) {
        d->close(true);
        return;
    }
    d->endListening();
    if (d->mode == Always)
        return;
    // Even a quiet room gives some noise. Nothing whatsoever means there is no
    // microphone, or it is muted.
    emit failed(d->anything ? tr("I didn't hear anything.") : tr("I didn't hear anything. Is your microphone connected and switched on?"));
}

void Voice::cancel() {
    d->microphone->close();
    for (Private::Clip *clip : std::exchange(d->clips, {}))
        d->drop(clip);
    d->endListening();
}

void Voice::forgetSaid() {
    // When it is quiet already, the last of it was said as well.
    const bool quiet = !d->clips.isEmpty() && !d->clips.last()->closed;
    for (Private::Clip *clip : std::exchange(d->clips, {}))
        d->drop(clip);
    if (quiet)
        d->forget();
}

void Voice::Private::endListening() {
    silence.stop();
    limit.stop();
    again.stop();
    forget();
    setObstacle({});
    if (!q->m_listening)
        return;
    q->m_listening = false;
    emit q->listeningChanged();
}

void Voice::Private::fail(const QString &message) {
    q->cancel();
    emit q->failed(message);
}

void Voice::Private::openAgain() {
    if (!q->m_listening)
        return;
    if (mayOpen && !mayOpen()) {
        again.start(4000);
        return;
    }
    detector = given ? given : rnnoise();
    microphone->open(true);
}

// Of what is being said now, and not of what is on its way.
void Voice::Private::forget() {
    if (!clips.isEmpty() && !clips.last()->closed)
        drop(clips.takeLast());
    if (early)
        drop(std::exchange(early, nullptr));
    unload();
    goesOnLooking = true;
    looked = 0;
    ++turn;
    waiting.clear();
    samples.clear();
    pauses.clear();
    frames = voiced = 0;
    first = last = -1;
    lately = 0;
    played = -1;
    staysHere = !soundWillDo;
    begun = false;
    setSpeaking(false);
    setLevel(0);
}

void Voice::Private::setLevel(qreal level) {
    if (q->m_level == level)
        return;
    q->m_level = level;
    emit q->levelChanged();
}

void Voice::Private::setSpeaking(bool speaking) {
    if (q->m_speaking == speaking)
        return;
    q->m_speaking = speaking;
    emit q->speakingChanged();
}

void Voice::Private::setObstacle(const QString &obstacle) {
    if (q->m_obstacle == obstacle)
        return;
    q->m_obstacle = obstacle;
    emit q->obstacleChanged();
}

void Voice::Private::hear(const QList<qint16> &more) {
    if (!q->m_listening)
        return;
    silence.start();
    losses = 0;
    if (q->m_obstacle == "taken")
        return;
    waiting += more;
    // Whoever is told of something may end it all.
    while (q->m_listening && waiting.size() >= Voice::frame) {
        const QList<qint16> now = waiting.first(Voice::frame);
        waiting.remove(0, Voice::frame);
        frame(now.constData());
    }
}

void Voice::Private::frame(const qint16 *now) {
    const bool dead = std::all_of(now, now + Voice::frame, [](qint16 sample) { return sample == 0; });
    anything = anything || !dead;
    silent = dead ? silent + 1 : 0;
    if (mode == Always)
        setObstacle(silent >= perSecond ? "muted" : "");

    const float chance = detector(now);
    thinner.add(now, samples);
    ++frames;
    if (microphone->playing())
        played = frames;
    lately = (lately << 1 | (chance > 0.8f)) & 0x3ff;
    if (!begun && qPopulationCount(lately) >= 6) {
        begun = true;
        if (first < 0)
            first = std::max(0, frames - 10);
        voiced = std::max(voiced, int(qPopulationCount(lately)));
        last = frames;
        setSpeaking(true);
        if (!q->m_listening)
            return;
    } else if (chance > 0.5f && (begun || mode == Held)) {
        // Somebody who holds the key down is saying something, however softly.
        if (first < 0)
            first = frames;
        last = frames;
        ++voiced;
        if (!clips.isEmpty() && !clips.last()->closed && ++clips.last()->voiced >= 5) {
            // They weren't done, but what they said until then may be something to begin with.
            Clip *guess = clips.takeLast();
            pauses << Pause{(frames - guess->last) * (1000 / perSecond), guess->written, guess->done ? guess->patience : 0};
            if (!early && guess->process && (guess->loaded || guess->byParakeet) && meanwhile && goesOnLooking)
                early = guess;
            else
                drop(guess);
        }
        load();
        // On the processor each look keeps most of it busy for half a second.
        if (voiced - looked >= qMax(goesByParakeet() ? 2 * lookEvery : lookEvery, voiced / ::lookAgain) && !(busy && busy())) {
            lookAhead();
            // That took the model along, and this may have been their last word.
            load();
        }
    }

    // 25 times a second is enough to see.
    if (frames % 4 == 0 && (mode == Held || begun)) {
        // A voice is heard as decibels: -50 is a quiet room, -10 is close by.
        const int count = std::min<int>(samples.size(), 4 * small);
        const qreal decibels = 20 * std::log10(qMax(1e-5, loudness(samples.constData() + samples.size() - count, count)));
        setLevel(qBound(0.0, (decibels + 50) / 40, 1.0));
        if (!q->m_listening)
            return;
    }

    if (mode == Held) {
        if (frames >= longestHeld)
            q->finish();
        return;
    }
    if (!begun) {
        if (frames > before) {
            samples.remove(0, (frames - before) * small);
            played -= frames - before;
            frames = before;
        }
        return;
    }
    const int quiet = frames - last;
    const bool guessing = !clips.isEmpty() && !clips.last()->closed;
    // The worker may get ready in the middle of it.
    if (quiet >= (worker.ready ? soonAfter : guessAfter) && !guessing && voiced >= shortest && canWrite()) {
        // This has all of it in it.
        if (early)
            drop(std::exchange(early, nullptr));
        clips << cut();
        transcribe(clips.last());
        return;
    }
    const int enough = !guessing ? usualPatience : clips.last()->done ? clips.last()->patience : longestPatience;
    if (quiet * 10 < enough && frames < longest)
        return;
    if (voiced >= shortest)
        close();
    if (q->m_listening)
        forget();
}

// The part with speech in it, with a little room around it. Whisper has to be
// kept away from silence: it makes up words for it.
Voice::Private::Clip *Voice::Private::cut() {
    auto *clip = new Clip;
    clip->samples = samples.mid(from() * small, (to() - from()) * small);
    clip->began = Voice::now() - (frames - std::max(0, first)) * 10;
    clip->ended = Voice::now() - (frames - std::max(0, last)) * 10;
    clip->last = std::max(0, last);
    clip->alone = played < 0;
    clip->staysHere = staysHere;
    clip->turn = turn;
    return clip;
}

// This is all of it: what is being said now is over. Whoever hears of it may
// begin or end the listening, so in finish() that comes last.
void Voice::Private::close(bool andListening) {
    const bool guessed = !clips.isEmpty() && !clips.last()->closed;
    if (!guessed)
        clips << cut();
    Clip *clip = clips.last();
    clip->closed = true;
    clip->pauses = std::exchange(pauses, {});
    // The model that is loaded is for this, and would go with the rest.
    const Worker kept = guessed ? Worker() : std::exchange(worker, {});
    if (andListening)
        endListening();
    if (guessed) {
        deliver();
        return;
    }
    if (kept.process)
        unload();
    worker = kept.process ? kept : worker;
    transcribe(clip);
    // Whoever hears of it may have begun again.
    if (kept.process && worker.process == kept.process)
        unload();
}

void Voice::Private::drop(Clip *clip) {
    if (clip->process)
        end(clip->process);
    delete clip;
}

void Voice::Private::end(QProcess *process) {
    process->disconnect();
    connect(process, &QProcess::finished, process, &QObject::deleteLater);
    connect(process, &QProcess::errorOccurred, process, [process](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            process->deleteLater();
    });
    process->kill();
}

int Voice::Private::atWork() const {
    return std::count_if(clips.cbegin(), clips.cend(), [](const Clip *clip) { return clip->process; }) + (early ? 1 : 0);
}

// What it has to know before it hears anything. Few: it is only a few words.
QStringList Voice::Private::toldAbout(bool few) const {
    QStringList arguments, before;
    if (const QString spoken = language.isEmpty() && few && isWorthTelling(expected) ? expected : language; !spoken.isEmpty()) {
        arguments << "--language" << spoken;
        // The small models know few short Dutch answers: "ja, doe maar" came out as
        // "ja, domer". Said beforehand they do, and nothing else became a yes by it.
        // English does without, where it only made words out of noise.
        if (few && spoken == "nl")
            before << QStringLiteral("Ja, doe maar. Nee, niet doen. Stop maar. Wacht even. Wees even stil. Ga door.");
    }
    if (const QStringList known = names ? names() : QStringList(); !known.isEmpty())
        before << known.join(", ") + '.';
    if (!before.isEmpty())
        arguments << "--initial-prompt" << before.join(' ');
    return arguments + byOwnModel();
}

// The language, when that is known. Short answers come out in English without it, as they do with
// Voxtype. English as the only one that Voxtype is set to is how Omarchy always set it up, and
// says nothing of who talks.
QStringList Voice::Private::toldOmarchys(bool few) const {
    const bool unknown = languages.isEmpty() || languages == QStringList("auto") || languages == QStringList("en");
    const bool one = !unknown && languages.size() == 1, mayBe = unknown || languages.contains(expected);
    const QString spoken = !language.isEmpty() ? language : one ? languages.first() : few && mayBe ? expected : QString();
    return Hearing::knows(spoken) ? QStringList(spoken.section('-', 0, 0)) : QStringList();
}

// Loading it takes less than a tenth of a second, and nothing on a graphics card.
void Voice::Private::loadOmarchys(const QStringList &told) {
    QProcess *process = childProcess();
    worker = {process, told, false, true};
    listenTo(process);
    process->start(omarchysCommand(), Hearing::arguments(Voice::omarchys, told.value(0)));
}

// Somebody talks: whatever they turn out to say, the model is needed for it. A sentence
// that grows out of a few words is told of in another way.
void Voice::Private::load() {
    if (worker.process && frames % 25 != 0)
        return;
    if (goesByOmarchys()) {
        const QStringList told = toldOmarchys(isFew());
        // One that can't begin would be started over and over while they talk. Each sentence
        // still gives it another chance.
        if (worker.process ? worker.isOmarchys && worker.told == told : omarchysFails || atWork() >= atOnce)
            return;
        unload();
        loadOmarchys(told);
        return;
    }
    if (worker.isOmarchys)
        unload();
    if (!loads || suspect || goesByParakeet() || goesFromFile() || !mayUseCard() || slow >= slowEnough || (!worker.process && atWork() >= atOnce) || !canWrite())
        return;
    const QStringList told = toldAbout(isFew());
    if (worker.process) {
        if (worker.told == told)
            return;
        unload();
    }
    QProcess *process = childProcess();
    worker = {process, told, false, false};
    listenTo(process);
    process->start(transcriberProgram, QStringList{"--quiet", "transcribe-worker"} + told);
}

void Voice::Private::listenTo(QProcess *process) {
    connect(process, &QProcess::readyReadStandardOutput, q, [this, process] {
        if (worker.process != process || worker.ready || !process->peek(16).startsWith("READY\n"))
            return;
        worker.ready = true;
        if (!worker.isOmarchys && isBetterFromFile(*process))
            unload();
    });
    // It has nothing to end for yet, so it can't do this. The usual way still can. When it broke
    // down it may have been the card, and that shows in the next one.
    const auto lost = [this, process] {
        if (worker.process != process)
            return;
        if (std::exchange(worker, {}).isOmarchys) {
            omarchysFails = true;
            if (!std::exchange(omarchysIsBroken, true))
                emit q->modelChanged();
            process->deleteLater();
            return;
        }
        loads = suspect = process->exitStatus() == QProcess::CrashExit && process->error() != QProcess::FailedToStart;
        process->deleteLater();
    };
    connect(process, &QProcess::finished, q, lost);
    connect(process, &QProcess::errorOccurred, q, [lost](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            lost();
    });
}

void Voice::Private::unload() {
    if (QProcess *process = std::exchange(worker, {}).process)
        end(process);
}

// To the one that waits with the model loaded. It doesn't matter if that takes a moment
// longer: the sound waits for it.
bool Voice::Private::give(Clip *clip) {
    const bool few = clip->samples.size() < fewWords;
    if (!worker.process || (clip->byItself && !worker.isOmarchys) || (worker.isOmarchys ? goesBy(clip->withoutCard || !mayUseCard() || cardless) != Omarchys || worker.told != toldOmarchys(few)
                                                                : clip->withoutCard || goesBy() != Voxtype || worker.told != toldAbout(few)))
        return false;
    clip->byOmarchys = worker.isOmarchys;
    clip->told = worker.isOmarchys ? worker.told.value(0) : QString();
    clip->onCard = worker.ready || clip->byOmarchys;
    QProcess *process = clip->process = std::exchange(worker, {}).process;
    clip->loaded = true;
    process->disconnect();
    // It is done as soon as it has answered, and takes a moment to clear up after that.
    connect(process, &QProcess::readyReadStandardOutput, q, [this, clip, process] {
        const QByteArray written = process->peek(1024 * 1024);
        // It was given this before it was ready.
        if (!clip->onCard && written.startsWith("READY\n")) {
            clip->onCard = true;
            if (isBetterFromFile(*process)) {
                process->kill();
                return;
            }
        }
        if (const qsizetype answer = written.indexOf('{'); answer >= 0 && written.indexOf('\n', answer) > 0)
            transcribed(clip);
    });
    connect(process, &QProcess::finished, q, [this, clip] { transcribed(clip); });
    connect(process, &QProcess::errorOccurred, q, [this, clip](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            transcribed(clip);
    });
    QTimer::singleShot(60000, process, &QProcess::kill);
    clip->sinceGiven.start();
    tell(process, clip->samples.constData(), clip->samples.size());
    return true;
}

// All that it has to write down, as a Worker takes it.
void Voice::Private::tell(QProcess *process, const qint16 *samples, qsizetype count) {
    QByteArray sound(4 + count * 4, Qt::Uninitialized);
    qToLittleEndian(quint32(count), sound.data());
    for (qsizetype i = 0; i < count; ++i)
        qToLittleEndian(samples[i] / 32768.f, sound.data() + 4 + i * 4);
    process->write(sound);
    process->closeWriteChannel();
}

// While they go on talking.
void Voice::Private::lookAhead() {
    const bool byParakeet = goesByParakeet() && canWrite() && atWork() < atOnce;
    if (!meanwhile || !goesOnLooking || !quick || early || !(worker.ready || byParakeet) || (!clips.isEmpty() && !clips.last()->closed))
        return;
    looked = voiced;
    early = cut();
    if (byParakeet ? !write(early) : !give(early))
        delete std::exchange(early, nullptr);
}

void Voice::Private::lookedAhead() {
    const std::unique_ptr<Clip> clip(std::exchange(early, nullptr));
    if (!clip->text.isEmpty() && meanwhile && goesOnLooking && q->m_listening)
        goesOnLooking = meanwhile({clip->text, {}, clip->began, clip->alone, true, clip->turn});
}

void Voice::Private::transcribe(Clip *clip) {
    clip->waits = atWork() >= atOnce;
    if (clip->waits)
        return;
    if (!canWrite()) {
        // It was there when this began. Whoever waits for the text hears that it won't come.
        clip->trouble = q->howToGetIt();
        clip->done = true;
        deliver();
        return;
    }
    if (give(clip))
        return;
    if (goesBy(clip->withoutCard || !mayUseCard() || cardless) == Omarchys) {
        unload();
        loadOmarchys(toldOmarchys(clip->samples.size() < fewWords));
        if (give(clip))
            return;
        unload();
    }
    if (write(clip))
        return;
    clip->trouble = tr("There was no room in memory for the recording. Close something and try again.");
    clip->done = true;
    deliver();
}

bool Voice::Private::write(Clip *clip) {
    clip->byParakeet = goesBy(clip->withoutCard || !mayUseCard() || cardless) == Parakeet;
    // That one leaves the card to an AI on this PC.
    clip->withoutCard = clip->withoutCard || !mayUseCard() || clip->byParakeet;
    const QList<qint16> quiet(clip->byParakeet ? quietAround : 0, 0);
    const std::unique_ptr<Work> work = workOn(wav(quiet + clip->samples + quiet), clip->withoutCard);
    if (!work)
        return false;
    QProcess *process = clip->process = work->process;
    connect(process, &QProcess::finished, q, [this, clip] { transcribed(clip); });
    connect(process, &QProcess::errorOccurred, q, [this, clip](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            transcribed(clip);
    });
    // The first time after an update takes seconds, since the graphics card's
    // programs are built again; more than a minute is a hang.
    QTimer::singleShot(60000, process, &QProcess::kill);
    clip->sinceGiven.start();
    work->start(transcriberProgram, clip->byParakeet ? QStringList{"--quiet", "--source", "local", "--engine", "parakeet", "--model", parakeet} : onThisPc() + toldAbout(clip->samples.size() < fewWords));
    return true;
}

// The model is the user's own choice, here or in voxtype. The source is not: what
// they say here stays on this PC, even if their dictation doesn't.
QStringList Voice::Private::onThisPc() const {
    const QStringList arguments{"--quiet", "--source", "local"};
    return ownModel().isEmpty() ? arguments : arguments + QStringList{"--engine", "whisper"};
}

QStringList Voice::Private::byOwnModel() const { return ownModel().isEmpty() ? QStringList() : QStringList{"--model", ownModel()}; }

std::unique_ptr<Voice::Private::Work> Voice::Private::workOn(const QByteArray &sound, bool withoutCard) {
    // A file without a name, in memory: nobody can come across it, and it is
    // gone as soon as voxtype has read it, whatever happens to either of us.
    const QByteArray folder = qgetenv("XDG_RUNTIME_DIR");
    const int descriptor = folder.isEmpty() ? -1 : ::open(folder.constData(), O_TMPFILE | O_RDWR | O_CLOEXEC, 0600);
    auto work = std::make_unique<Work>();
    if (descriptor < 0 || !work->sound.open(descriptor, QIODevice::WriteOnly | QIODevice::Unbuffered, QFile::AutoCloseHandle)
        || work->sound.write(sound) != sound.size())
        return nullptr;
    QProcess *process = work->process = childProcess(descriptor);
    if (withoutCard) {
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        for (const char *cards : {"VK_DRIVER_FILES", "VK_ICD_FILENAMES"})
            environment.insert(cards, "/dev/null");
        environment.insert("CUDA_VISIBLE_DEVICES", "");
        process->setProcessEnvironment(environment);
    }
    return work;
}

// Descriptor: what it gets to read besides the usual three.
QProcess *Voice::Private::childProcess(int descriptor) {
    QProcess *process = new QProcess(q);
    process->setChildProcessModifier([parent = getpid(), descriptor] {
        // Nothing goes on when Omargo crashes. The parent is looked at as well,
        // for when it was gone before this was asked for.
        ::prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (::getppid() != parent)
            ::_exit(1);
        if (descriptor >= 0)
            ::fcntl(descriptor, F_SETFD, 0);
    });
    return process;
}

QString Voice::way() const {
    return d->goesByOmarchys() ? QStringLiteral("by Omarchy's own speech recognition, which needs no graphics card") : d->goesByParakeet() ? QStringLiteral("by Parakeet, which needs no graphics card") : !d->mayUseCard() ? QStringLiteral("without the graphics card, which had no room or doesn't work with this") : d->goesFromFile() ? QStringLiteral("from a file, which is quicker here than to load the model beforehand") : QString();
}

bool Voice::isShort(const QByteArray &sound) { return sound.size() - wav({}).size() < fewWords * qsizetype(sizeof(qint16)); }

void Voice::hearAgain(const QByteArray &sound, const QString &language, const QStringList &words, QObject *asker,
                      const std::function<void(const QString &plain, const QString &guess)> &then) {
    struct Both {
        QString plain, guess;
        int left = 2;
    };
    const auto both = std::make_shared<Both>();
    const auto ended = [both, then, asker = QPointer<QObject>(asker)] {
        if (--both->left == 0 && asker)
            then(both->plain, both->guess);
    };
    const bool byOmarchys = d->goesByOmarchys();
    for (const bool guesses : {false, true}) {
        // That one has no words in mind that it can be told.
        if (byOmarchys && !guesses) {
            QProcess *process = d->childProcess();
            const auto answered = [both, ended, process, language] {
                process->disconnect();
                const QByteArray written = process->readAllStandardOutput();
                const QString text = Hearing::withoutFillers(spoken(QJsonDocument::fromJson(written.mid(qMax<qsizetype>(0, written.indexOf('{')))).object()["text"].toString().toUtf8()), language);
                both->plain = isMadeUp(text) ? QString() : text;
                process->deleteLater();
                ended();
            };
            connect(process, &QProcess::finished, this, answered);
            connect(process, &QProcess::errorOccurred, this, [answered](QProcess::ProcessError error) {
                if (error == QProcess::FailedToStart)
                    answered();
            });
            QTimer::singleShot(10000, process, &QProcess::kill);
            process->start(d->omarchysCommand(), Hearing::arguments(omarchys, Hearing::knows(language) ? language : QString()));
            const QByteArray samples = sound.mid(wav({}).size());
            QList<qint16> all(samples.size() / 2);
            qFromLittleEndian<qint16>(samples.constData(), all.size(), all.data());
            Private::tell(process, all.constData(), all.size());
            continue;
        }
        const std::unique_ptr<Private::Work> work = d->hasVoxtype() ? d->workOn(sound, !d->mayUseCard()) : nullptr;
        if (!work) {
            QTimer::singleShot(0, this, ended);
            continue;
        }
        QProcess *process = work->process;
        connect(process, &QProcess::finished, this, [both, ended, guesses, process](int code, QProcess::ExitStatus status) {
            const QString text = code == 0 && status == QProcess::NormalExit ? spoken(process->readAllStandardOutput()) : QString();
            (guesses ? both->guess : both->plain) = isMadeUp(text) ? QString() : text;
            process->deleteLater();
            ended();
        });
        connect(process, &QProcess::errorOccurred, this, [ended, process](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart)
                return;
            process->deleteLater();
            ended();
        });
        // Somebody waits for an answer to what they said.
        QTimer::singleShot(10000, process, &QProcess::kill);
        QStringList arguments = d->onThisPc() + d->byOwnModel();
        if (!language.isEmpty())
            arguments << "--language" << language;
        if (guesses)
            arguments << "--initial-prompt" << words.join(", ") + '.';
        work->start(d->transcriberProgram, arguments);
    }
}

void Voice::Private::transcribed(Clip *clip) {
    QProcess *process = std::exchange(clip->process, nullptr);
    if (std::exchange(clip->loaded, false)) {
        const QByteArray written = process->readAllStandardOutput();
        const QJsonObject answer = QJsonDocument::fromJson(written.mid(qMax<qsizetype>(0, written.indexOf('{')))).object();
        process->disconnect();
        connect(process, &QProcess::finished, process, &QObject::deleteLater);
        if (process->state() == QProcess::NotRunning)
            process->deleteLater();
        const bool ok = answer["ok"].toBool(), byOmarchys = std::exchange(clip->byOmarchys, false);
        const auto text = [&] {
            const QString said = spoken(answer["text"].toString().toUtf8());
            return byOmarchys ? Hearing::withoutFillers(said, !clip->told.isEmpty() ? clip->told : expected == "pt" ? expected : QString()) : said;
        };
        if (byOmarchys) {
            omarchysFails = !ok;
            if (ok && std::exchange(omarchysIsBroken, false))
                emit q->modelChanged();
            // It did what the card couldn't.
            if (ok && clip != early && std::exchange(clip->failedThere, false))
                cardFailed();
        }
        else if (ok) {
            restsFor = 0;
            if (clip != early)
                timed(*clip, clip->sinceGiven.elapsed(), true);
        }
        // What breaks down there does so again, and each time takes seconds.
        else if (process->state() == QProcess::NotRunning && process->exitStatus() == QProcess::CrashExit && !goesFromFile() && mayUseCard())
            clip->withoutCard = clip->failedThere = true;
        // The first one after an update builds the graphics card's programs again.
        quick = !ok || clip->sinceGiven.elapsed() < longEnough(*clip);
        if (clip == early) {
            clip->text = ok ? text() : QString();
            lookedAhead();
            goOn();
            return;
        }
        if (!ok && byOmarchys && !hasVoxtype()) {
            clip->trouble = tr("Omarchy's speech recognition couldn't turn that into text.");
            wroteDown(clip);
            return;
        }
        if (!ok) {
            clip->byItself = clip->byItself || !byOmarchys;
            transcribe(clip);
            return;
        }
        clip->text = text();
        wroteDown(clip);
        return;
    }
    clip->text = spoken(process->readAllStandardOutput());
    const QByteArray errors = process->readAllStandardError();
    // A large model or a game that is loaded as well can leave no room on the graphics card,
    // and each card says so in its own way, or just breaks down. Without the card it takes
    // longer, and it always goes.
    const bool failed = process->exitCode() != 0 || process->exitStatus() == QProcess::CrashExit || process->error() == QProcess::FailedToStart;
    if (std::exchange(clip->byParakeet, false)) {
        // What they say is still written down, as if it weren't there.
        parakeetFails = failed;
        quick = failed || clip->sinceGiven.elapsed() < longEnough(*clip);
        if (clip == early) {
            process->deleteLater();
            if (failed)
                clip->text.clear();
            lookedAhead();
            goOn();
            return;
        }
        if (failed) {
            process->deleteLater();
            clip->withoutCard = clip->failedThere || !mayUseCard();
            transcribe(clip);
            return;
        }
    }
    const bool unknown = errors.contains("odel not found");
    if (failed && !unknown && !clip->withoutCard && process->error() != QProcess::FailedToStart) {
        process->deleteLater();
        clip->withoutCard = clip->failedThere = true;
        transcribe(clip);
        return;
    }
    if (!failed && std::exchange(clip->failedThere, false))
        cardFailed();
    else if (!failed && !clip->withoutCard) {
        restsFor = 0;
        // So it isn't the card, but the loading beforehand that doesn't work here.
        if (std::exchange(suspect, false))
            loads = false;
    }
    if (!failed)
        timed(*clip, clip->sinceGiven.elapsed(), false);
    if (unknown)
        clip->trouble = tr("Voxtype has no speech model yet. Choose one with: %1").arg(Voice::hasCommand("omarchy-voxtype-model") ? "omarchy voxtype model" : "voxtype setup --download");
    else if (process->error() != QProcess::UnknownError || process->exitCode() != 0)
        clip->trouble = tr("Voxtype couldn't turn that into text. See what is wrong with: %1").arg("voxtype doctor");
    // What it wrote before it broke off can be anything, and a "yes" among it answers nothing.
    if (!clip->trouble.isEmpty())
        clip->text.clear();
    process->deleteLater();
    wroteDown(clip);
}

// It went without the card what didn't with it.
void Voice::Private::cardFailed() {
    suspect = false;
    if (!mayUseCard())
        return; // Two at the same time.
    restsFor = qBound(firstRest, 2 * restsFor, longestRest);
    cardRests.setRemainingTime(std::chrono::minutes(restsFor));
    unload();
}

void Voice::tryCardAgain() {
    d->cardRests = QDeadlineTimer();
    d->restsFor = d->slow = 0;
    d->compared = d->suspect = d->cardless = d->parakeetFails = d->omarchysFails = false;
    d->fromFile = QDeadlineTimer();
}

// In milliseconds: longer than this for what was said is slow.
int Voice::Private::longEnough(const Clip &clip) const {
    return qBound(quickEnough, int(clip.samples.size() / small * (1000 / perSecond) / ofWhatWasSaid), slowestLook);
}

// The same sentence isn't written down twice for this. Two that were slow, and then one from a
// file: if that was quicker, it goes that way for half an hour.
void Voice::Private::timed(const Clip &clip, int took, bool loaded) {
    if (compared || clip.samples.size() > 10 * rate)
        return;
    if (loaded) {
        slow = took > longEnough(clip) ? slow + 1 : 0;
        tookLoaded = took;
    } else if (slow >= slowEnough && !clip.withoutCard) {
        slow = 0;
        compared = took >= tookLoaded;
        if (!compared)
            fromFile.setRemainingTime(std::chrono::minutes(30));
    }
}

QStringList Voice::cards{"/dev/dri/", "/dev/nvidia", "/dev/kfd", "/dev/dxg", "/dev/accel/"};

bool Voice::Private::lacksCard(const QProcess &process) {
    const QDir files(QString("/proc/%1/fd").arg(process.processId()));
    const QFileInfoList all = files.entryInfoList(QDir::Files | QDir::System | QDir::Hidden);
    // Nothing at all can be seen of one that has ended by now.
    return !all.isEmpty() && std::none_of(all.begin(), all.end(), [](const QFileInfo &file) {
        const QString target = file.symLinkTarget();
        return std::any_of(cards.begin(), cards.end(), [&target](const QString &card) { return target.startsWith(card); });
    });
}

// Once it is ready it has opened the card, if there is one that it can use.
bool Voice::Private::isBetterFromFile(const QProcess &process) {
    if (!lacksCard(process))
        return false;
    fromFile = QDeadlineTimer(QDeadlineTimer::Forever);
    cardless = true;
    return true;
}

void Voice::Private::wroteDown(Clip *clip) {
    clip->done = true;
    clip->written = clip->closed ? int(Voice::now() - clip->ended) : (frames - clip->last) * (1000 / perSecond);
    // A pause in the middle of it is as good a moment as any.
    if (!clip->closed && clip == clips.last() && !clip->text.isEmpty() && meanwhile && goesOnLooking && quick && (loads || goesBy() != Voxtype)) {
        Said soFar{clip->text, {}, clip->began, clip->alone, true, clip->turn};
        soFar.quiet = true;
        goesOnLooking = meanwhile(soFar);
    }
    if (patience && !clip->text.isEmpty())
        clip->patience = patience(clip->text);
    goOn();
    deliver();
}

void Voice::Private::goOn() {
    // More than one of them when the first can't be, such as without Voxtype by now.
    while (atWork() < atOnce) {
        const auto next = std::find_if(clips.cbegin(), clips.cend(), [](const Clip *other) { return other->waits; });
        if (next == clips.cend())
            break;
        transcribe(*next);
    }
}

void Voice::Private::deliver() {
    while (!clips.isEmpty() && clips.first()->closed && clips.first()->done) {
        const std::unique_ptr<Clip> clip(clips.takeFirst());
        const bool always = q->m_listening && mode == Always;
        // The sound is there either way, when that may go to the AI.
        const bool soundGoes = soundWillDo && !clip->staysHere;
        if (!clip->trouble.isEmpty() && !soundGoes) {
            if (always)
                q->cancel();
            emit q->failed(clip->trouble);
            return;
        }
        const bool written = clip->trouble.isEmpty() && canWrite();
        if (written && clip->text.isEmpty() && mode == Held) {
            emit q->failed(tr("I didn't hear anything."));
            continue;
        }
        if (clip->text.isEmpty() && !soundGoes)
            continue;
        if (written && (clip->text.isEmpty() || (mode == Always && isMadeUp(clip->text))))
            continue;
        emit q->heard({clip->text, wav(clip->samples), clip->began, clip->alone, !soundGoes, clip->turn, clip->ended, clip->written, clip->patience, clip->pauses});
    }
}
