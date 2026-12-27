#include "voice.h"

#include <QElapsedTimer>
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
#include <csignal>
#include <fcntl.h>
#include <sys/prctl.h>
#include <unistd.h>
#include <utility>

namespace {

constexpr int rate = 16000; // What speech models are trained on, in samples a second.
constexpr int frame = rate / 100; // Loudness is judged in steps of 10 ms.
constexpr int window = rate / 25; // And shown 25 times a second.
constexpr int shortest = rate * 3 / 10;
constexpr int longest = rate * 120;

qreal loudness(const qint16 *samples, int count) {
    qreal sum = 0;
    for (int i = 0; i < count; ++i)
        sum += qreal(samples[i]) * samples[i];
    return std::sqrt(sum / count) / 32768;
}

// The part with speech in it, with a little room around it, or nothing at all.
// Whisper has to be kept away from silence: it makes up words for it, such as
// "Thank you".
QList<qint16> speech(const QList<qint16> &samples) {
    if (samples.size() < shortest)
        return {};
    QList<qreal> frames;
    for (int at = 0; at + frame <= samples.size(); at += frame)
        frames << loudness(samples.constData() + at, frame);

    // A room is never quite silent, and every microphone hisses differently, so
    // speech is what stands out from the quietest moments. The upper bound is
    // for a clip without a quiet moment, where those are speech too.
    QList<qreal> sorted = frames;
    std::sort(sorted.begin(), sorted.end());
    const qreal threshold = qBound(0.0015, sorted.at(sorted.size() / 10) * 3, 0.02);
    const auto loud = [threshold](qreal value) { return value > threshold; };
    // Less than a tenth of a second is the click of a key.
    if (std::count_if(frames.cbegin(), frames.cend(), loud) < 10)
        return {};

    const int first = std::find_if(frames.cbegin(), frames.cend(), loud) - frames.cbegin();
    const int last = frames.crend() - std::find_if(frames.crbegin(), frames.crend(), loud);
    const int room = 20, from = qMax(0, first - room) * frame;
    return samples.mid(from, (last + room) * frame - from);
}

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

} // namespace

struct Voice::Private {
    explicit Private(Voice *voice) : q(voice) {}

    QProcess *run();
    void drop(QProcess *&process);
    void hear();
    void stopListening();
    void recorded();
    void transcribe(const QList<qint16> &samples);
    void transcribed();
    void setLevel(qreal level);
    int samples() const { return qMin<qsizetype>((sound.size() - header) / 2, longest); }

    Voice *q;
    QString recorderProgram;
    QString transcriberProgram;
    QString language;
    bool wasAvailable = false;

    QProcess *recorder = nullptr;
    QProcess *transcriber = nullptr;
    QByteArray sound; // As the recorder gives it: a header, then the samples.
    qsizetype header = 0;
    int measured = 0;
    QElapsedTimer opened;
};

Voice::Voice(const QString &recorder, const QString &transcriber, QObject *parent)
    : QObject(parent), d(new Private(this)) {
    d->recorderProgram = recorder.isEmpty() ? "pw-record" : recorder;
    d->transcriberProgram = transcriber.isEmpty() ? "voxtype" : transcriber;
    d->wasAvailable = available();
}

// Including those cancelled a moment ago. After a SIGKILL the wait is over in
// a few milliseconds, and nothing outlives the app.
Voice::~Voice() {
    const QList<QProcess *> processes = findChildren<QProcess *>();
    for (QProcess *process : processes) {
        process->disconnect();
        process->kill();
        process->waitForFinished(1000);
    }
    delete d;
}

bool Voice::available() const {
    return !QStandardPaths::findExecutable(d->recorderProgram).isEmpty()
        && !QStandardPaths::findExecutable(d->transcriberProgram).isEmpty();
}

QString Voice::missing() const {
    if (QStandardPaths::findExecutable(d->transcriberProgram).isEmpty())
        return tr("To talk to Omargo, first install Voxtype, Omarchy's dictation: %1")
            .arg("omarchy install dictation voxtype");
    if (QStandardPaths::findExecutable(d->recorderProgram).isEmpty())
        return tr("To talk to Omargo, first install the program that records sound: %1")
            .arg("omarchy pkg add pipewire-audio");
    return {};
}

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

void Voice::start() {
    if (m_listening)
        return;
    // Whoever starts talking again no longer cares about what came before.
    cancel();

    if (available() != d->wasAvailable) {
        d->wasAvailable = !d->wasAvailable;
        emit availableChanged();
    }
    if (!d->wasAvailable) {
        emit failed(missing());
        return;
    }

    d->sound.clear();
    d->header = 0;
    d->measured = 0;
    d->opened.start();
    d->recorder = d->run();
    connect(d->recorder, &QProcess::readyReadStandardOutput, this, [this] { d->hear(); });
    connect(d->recorder, &QProcess::finished, this, [this] { d->recorded(); });
    connect(d->recorder, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            d->recorded();
    });
    m_listening = true;
    // Asked for no format, pw-record writes .au: the one that can be streamed.
    // --raw would do too, but holds back an eighth of a second at a time, which
    // makes for a jumpy level.
    d->recorder->start(d->recorderProgram, {"--rate", QString::number(rate), "--channels", "1", "--format", "s16",
                                            "--latency", "40ms", "-"});
    // Counted in time as well: a microphone that was unplugged gives no more sound.
    QTimer::singleShot(longest / rate * 1000 + 2000, d->recorder, [this] { finish(); });
    emit listeningChanged();
}

void Voice::finish() {
    if (!m_listening)
        return;
    // Until it has started it is a copy of Omargo, which would end instead.
    if (d->recorder->state() == QProcess::Starting)
        connect(d->recorder, &QProcess::started, d->recorder, &QProcess::terminate);
    else
        d->recorder->terminate();
    QTimer::singleShot(500, d->recorder, &QProcess::kill);
    d->stopListening();
}

void Voice::cancel() {
    d->drop(d->recorder);
    d->drop(d->transcriber);
    d->sound.clear();
    d->stopListening();
}

QProcess *Voice::Private::run() {
    auto *process = new QProcess(q);
    // The microphone must not stay open when Omargo crashes. The parent is
    // looked at as well, for when it was gone before this was asked for.
    process->setChildProcessModifier([parent = getpid()] {
        ::prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (::getppid() != parent)
            ::_exit(1);
    });
    return process;
}

void Voice::Private::drop(QProcess *&process) {
    QProcess *dropped = std::exchange(process, nullptr);
    if (!dropped)
        return;
    dropped->disconnect();
    connect(dropped, &QProcess::finished, dropped, &QObject::deleteLater);
    connect(dropped, &QProcess::errorOccurred, dropped, [dropped](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            dropped->deleteLater();
    });
    dropped->kill();
}

void Voice::Private::stopListening() {
    setLevel(0);
    if (!q->m_listening)
        return;
    q->m_listening = false;
    emit q->listeningChanged();
}

void Voice::Private::setLevel(qreal level) {
    if (q->m_level == level)
        return;
    q->m_level = level;
    emit q->levelChanged();
}

void Voice::Private::hear() {
    sound += recorder->readAllStandardOutput();
    // ".snd", then where the samples begin. They are big-endian.
    if (!header && sound.size() >= 8 && sound.startsWith(".snd"))
        header = qFromBigEndian<quint32>(sound.constData() + 4);
    if (!header || sound.size() < header)
        return;

    // Only the latest window counts: when several come at once, the earlier
    // ones are already in the past.
    const int whole = samples() / window * window;
    if (whole > measured && q->m_listening) {
        QList<qint16> latest(window);
        qFromBigEndian<qint16>(sound.constData() + header + (whole - window) * 2, window, latest.data());
        measured = whole;
        // A voice is heard as decibels: -50 is a quiet room, -10 is close by.
        const qreal decibels = 20 * std::log10(qMax(1e-5, loudness(latest.constData(), window)));
        setLevel(qBound(0.0, (decibels + 50) / 40, 1.0));
    }
    if (samples() == longest)
        q->finish();
}

// The recorder is gone, because finish() asked for it or because it couldn't
// go on.
void Voice::Private::recorded() {
    const QProcess *ended = recorder;
    hear();
    if (recorder != ended) // Cancelled by whoever watches the level.
        return;
    recorder->deleteLater();
    recorder = nullptr;
    const QByteArray heard = std::exchange(sound, {});
    if (q->m_listening) {
        stopListening();
        emit q->failed(tr("Omargo couldn't use the microphone. Check that it is connected and try again."));
        return;
    }

    QList<qint16> samples;
    if (header && heard.size() > header) {
        samples.resize(qMin<qsizetype>((heard.size() - header) / 2, longest));
        qFromBigEndian<qint16>(heard.constData() + header, samples.size(), samples.data());
    }
    // Even a quiet room gives some noise. Nothing whatsoever for a second means
    // there is no microphone, or it is muted.
    if (opened.elapsed() > 1000 && std::all_of(samples.cbegin(), samples.cend(), [](qint16 s) { return s == 0; })) {
        emit q->failed(tr("I didn't hear anything. Is your microphone connected and switched on?"));
        return;
    }
    const QList<qint16> said = speech(samples);
    if (said.isEmpty()) {
        emit q->failed(tr("I didn't hear anything."));
        return;
    }
    transcribe(said);
}

void Voice::Private::transcribe(const QList<qint16> &samples) {
    // A file without a name, in memory: nobody can come across it, and it is
    // gone as soon as voxtype has read it, whatever happens to either of us.
    const QByteArray folder = qgetenv("XDG_RUNTIME_DIR"), contents = wav(samples);
    const int descriptor = folder.isEmpty() ? -1 : ::open(folder.constData(), O_TMPFILE | O_RDWR | O_CLOEXEC, 0600);
    QFile clip;
    if (descriptor < 0 || !clip.open(descriptor, QIODevice::WriteOnly | QIODevice::Unbuffered, QFile::AutoCloseHandle)
        || clip.write(contents) != contents.size()) {
        emit q->failed(tr("There was no room in memory for the recording. Close something and try again."));
        return;
    }

    transcriber = run();
    transcriber->setChildProcessModifier([modifier = transcriber->childProcessModifier(), descriptor] {
        modifier();
        ::fcntl(descriptor, F_SETFD, 0);
    });
    connect(transcriber, &QProcess::finished, q, [this] { transcribed(); });
    connect(transcriber, &QProcess::errorOccurred, q, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            transcribed();
    });
    // The first time after an update takes seconds, since the graphics card's
    // programs are built again; more than a minute is a hang.
    QTimer::singleShot(60000, transcriber, &QProcess::kill);
    // The model is the user's own choice in voxtype. The source is not: what
    // they say here stays on this PC, even if their dictation doesn't.
    QStringList arguments{"--quiet", "--source", "local"};
    if (!language.isEmpty())
        arguments << "--language" << language;
    transcriber->start(transcriberProgram, arguments << "transcribe" << QString("/proc/self/fd/%1").arg(descriptor));
}

void Voice::Private::transcribed() {
    const bool worked = transcriber->error() == QProcess::UnknownError && transcriber->exitCode() == 0;
    const QString text = spoken(transcriber->readAllStandardOutput());
    const bool noModel = transcriber->readAllStandardError().contains("odel not found");
    transcriber->deleteLater();
    transcriber = nullptr;

    if (noModel)
        emit q->failed(tr("Voxtype has no speech model yet. Choose one with: %1").arg("omarchy voxtype model"));
    else if (!worked)
        emit q->failed(tr("Voxtype couldn't turn that into text. See what is wrong with: %1").arg("voxtype doctor"));
    else if (text.isEmpty())
        emit q->failed(tr("I didn't hear anything."));
    else
        emit q->heard(text);
}
