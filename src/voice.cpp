#include "voice.h"

#include <QDateTime>
#include <QFile>
#include <QList>
#include <QLocale>
#include <QMap>
#include <QProcess>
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
constexpr int guessAfter = 30; // Then the text is worked out already.
constexpr int shortest = 10; // Less speech than that is a cough, or a key.
constexpr int longestHeld = 120 * perSecond, longest = 60 * perSecond;
// In milliseconds. The longest is also for a text that isn't there yet: until
// then nobody knows whether they are in the middle of a sentence.
constexpr int usualPatience = 800, longestPatience = 1800;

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
        bool closed = false, done = false;
        int voiced = 0; // How much was said since; a little is only a breath.
        int patience = usualPatience;
    };

    Private(Voice *voice, Microphone *microphone) : q(voice), microphone(microphone) {}

    void hear(const QList<qint16> &samples);
    void frame(const qint16 *samples);
    void forget();
    Clip *cut();
    void close(bool andListening = false);
    void transcribe(Clip *clip);
    void transcribed(Clip *clip);
    void deliver();
    void drop(Clip *clip);
    void openAgain();
    void endListening();
    void fail(const QString &message);
    void setLevel(qreal level);
    void setSpeaking(bool speaking);
    void setObstacle(const QString &obstacle);
    bool canWrite() const { return !QStandardPaths::findExecutable(transcriberProgram).isEmpty(); }

    Voice *q;
    Microphone *microphone;
    QString transcriberProgram, language;
    Detector given, detector;
    std::function<int(const QString &)> patience;
    bool soundWillDo = false, wasAvailable = false;

    Mode mode = Held;
    Thinner thinner;
    QList<qint16> waiting; // From the microphone, less than a frame.
    QList<qint16> samples; // Of what is being said, or just before it.
    int frames = 0; // In samples.
    int first = -1, last = -1, voiced = 0; // Of the frames with speech in them.
    quint32 lately = 0; // The last ten frames, a bit for each with speech.
    int silent = 0; // Without any sound at all, in frames.
    bool begun = false, anything = false;
    int played = -1; // The last frame in which something else could be heard.
    int losses = 0;
    QTimer silence, limit;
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
        // Who else records is found out again.
        d->setObstacle({});
        // PipeWire starts again when its settings change.
        if (d->mode == Always && ++d->losses < 6)
            QTimer::singleShot(1000, this, [this] { d->openAgain(); });
        else
            d->fail(tr("Omargo couldn't use the microphone. Check that it is connected and try again."));
    });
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
    delete d;
}

bool Voice::available() const { return d->soundWillDo || d->canWrite(); }

QString Voice::missing() const {
    if (available())
        return {};
    return tr("To talk to Omargo, first install Voxtype, Omarchy's dictation: %1").arg("omarchy install dictation voxtype");
}

void Voice::setSoundWillDo(bool will) {
    d->soundWillDo = will;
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

void Voice::setLanguage(const QString &code) {
    static const QRegularExpression aCode("^[a-z]{2,3}$");
    d->language = aCode.match(code).hasMatch() ? code : QString();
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
    d->silence.start();
    if (mode == Held)
        d->limit.start();
    d->microphone->open(goesOn);
    emit listeningChanged();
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

void Voice::Private::endListening() {
    silence.stop();
    limit.stop();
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
    detector = given ? given : rnnoise();
    microphone->open(true);
}

// Of what is being said now, and not of what is on its way.
void Voice::Private::forget() {
    if (!clips.isEmpty() && !clips.last()->closed)
        drop(clips.takeLast());
    waiting.clear();
    samples.clear();
    frames = voiced = 0;
    first = last = -1;
    lately = 0;
    played = -1;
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
        if (!clips.isEmpty() && !clips.last()->closed && ++clips.last()->voiced >= 5)
            drop(clips.takeLast());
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
    if (quiet == guessAfter && !guessing && voiced >= shortest && canWrite()) {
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
    const int from = std::max(0, first - before), to = std::min(frames, last + after);
    clip->samples = samples.mid(from * small, (to - from) * small);
    clip->began = Voice::now() - (frames - std::max(0, first)) * 10;
    clip->alone = played < 0;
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
    if (andListening)
        endListening();
    if (guessed)
        deliver();
    else
        transcribe(clip);
}

void Voice::Private::drop(Clip *clip) {
    if (QProcess *process = clip->process) {
        process->disconnect();
        connect(process, &QProcess::finished, process, &QObject::deleteLater);
        connect(process, &QProcess::errorOccurred, process, [process](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart)
                process->deleteLater();
        });
        process->kill();
    }
    delete clip;
}

void Voice::Private::transcribe(Clip *clip) {
    if (!canWrite()) {
        clip->done = true;
        deliver();
        return;
    }
    // A file without a name, in memory: nobody can come across it, and it is
    // gone as soon as voxtype has read it, whatever happens to either of us.
    const QByteArray folder = qgetenv("XDG_RUNTIME_DIR"), contents = wav(clip->samples);
    const int descriptor = folder.isEmpty() ? -1 : ::open(folder.constData(), O_TMPFILE | O_RDWR | O_CLOEXEC, 0600);
    QFile file;
    if (descriptor < 0 || !file.open(descriptor, QIODevice::WriteOnly | QIODevice::Unbuffered, QFile::AutoCloseHandle)
        || file.write(contents) != contents.size()) {
        clip->trouble = tr("There was no room in memory for the recording. Close something and try again.");
        clip->done = true;
        deliver();
        return;
    }

    QProcess *process = clip->process = new QProcess(q);
    process->setChildProcessModifier([parent = getpid(), descriptor] {
        // Nothing goes on when Omargo crashes. The parent is looked at as well,
        // for when it was gone before this was asked for.
        ::prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (::getppid() != parent)
            ::_exit(1);
        ::fcntl(descriptor, F_SETFD, 0);
    });
    connect(process, &QProcess::finished, q, [this, clip] { transcribed(clip); });
    connect(process, &QProcess::errorOccurred, q, [this, clip](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            transcribed(clip);
    });
    // The first time after an update takes seconds, since the graphics card's
    // programs are built again; more than a minute is a hang.
    QTimer::singleShot(60000, process, &QProcess::kill);
    // The model is the user's own choice in voxtype. The source is not: what
    // they say here stays on this PC, even if their dictation doesn't.
    QStringList arguments{"--quiet", "--source", "local"};
    if (!language.isEmpty())
        arguments << "--language" << language;
    process->start(transcriberProgram, arguments << "transcribe" << QString("/proc/self/fd/%1").arg(descriptor));
}

void Voice::Private::transcribed(Clip *clip) {
    QProcess *process = std::exchange(clip->process, nullptr);
    clip->text = spoken(process->readAllStandardOutput());
    if (process->readAllStandardError().contains("odel not found"))
        clip->trouble = tr("Voxtype has no speech model yet. Choose one with: %1").arg("omarchy voxtype model");
    else if (process->error() != QProcess::UnknownError || process->exitCode() != 0)
        clip->trouble = tr("Voxtype couldn't turn that into text. See what is wrong with: %1").arg("voxtype doctor");
    process->deleteLater();
    clip->done = true;
    if (patience && !clip->text.isEmpty())
        clip->patience = patience(clip->text);
    deliver();
}

void Voice::Private::deliver() {
    while (!clips.isEmpty() && clips.first()->closed && clips.first()->done) {
        const std::unique_ptr<Clip> clip(clips.takeFirst());
        const bool always = q->m_listening && mode == Always;
        // The sound is there either way.
        if (!clip->trouble.isEmpty() && !soundWillDo) {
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
        if (clip->text.isEmpty() && !soundWillDo)
            continue;
        if (written && (clip->text.isEmpty() || (mode == Always && isMadeUp(clip->text))))
            continue;
        emit q->heard({clip->text, wav(clip->samples), clip->began, clip->alone});
    }
}
