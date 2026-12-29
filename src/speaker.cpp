#include "speaker.h"

#include "codexvoice.h"
#include "settings.h"
#include "soundlink.h"

#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QtEndian>
#include <csignal>
#include <sys/prctl.h>
#include <unistd.h>
#include <utility>

namespace {

// More than this is read a lot quicker than it is listened to.
constexpr int mostSaid = 600;
constexpr int rest = 5 * 60000;

QRegularExpression unicode(const char *pattern, QRegularExpression::PatternOptions more = {}) {
    return QRegularExpression(QString::fromUtf8(pattern), QRegularExpression::UseUnicodePropertiesOption | more);
}

QStringList wordsOf(const QString &text) {
    static const QRegularExpression between = unicode("[^\\p{L}\\p{N}]+");
    return text.toLower().split(between, Qt::SkipEmptyParts);
}

// Nothing goes on when Omargo crashes.
void tie(QProcess *process) {
    process->setChildProcessModifier([parent = getpid()] {
        ::prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (::getppid() != parent)
            ::_exit(1);
    });
}

// eSpeak writes a sound file, always with one channel of 16 bits. Gives where the
// samples in it begin, or -1 while that isn't there yet. How long the file says that
// its parts are is only right for those before the samples: it is written before
// the rest is known.
qsizetype samplesIn(const QByteArray &file, int *rate) {
    if (!file.startsWith("RIFF") || file.mid(8, 4) != "WAVE")
        return -1;
    for (qsizetype at = 12; at + 8 <= file.size();) {
        const QByteArray name = file.mid(at, 4);
        const auto number = [&](qsizetype where) { return qsizetype(qFromLittleEndian<quint32>(file.sliced(at + where, 4).constData())); };
        if (name == "data")
            return *rate > 0 ? at + 8 : -1;
        if (name == "fmt " && at + 16 <= file.size())
            *rate = int(number(12));
        at += 8 + number(4) + number(4) % 2;
    }
    return -1;
}

} // namespace

Speaker::Places Speaker::usual() {
    Places places;
    const QString data = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    places.voices = {data + "/omargo/voices", data + "/piper-voices", data + "/piper", "/usr/share/piper-voices"};
    return places;
}

Speaker::Speaker(const Places &places, QObject *parent) : QObject(parent), m_places(places) {
    m_resting.setSingleShot(true);
    m_resting.setInterval(rest);
    connect(&m_resting, &QTimer::timeout, this, &Speaker::judge);
    lookAgain();
}

Speaker::~Speaker() {
    // Codex isn't killed but asked to end: it may be writing down its sign-in.
    for (QProcess *process : findChildren<QProcess *>(Qt::FindDirectChildrenOnly)) {
        process->disconnect();
        process->kill();
        process->waitForFinished(1000);
    }
}

void Speaker::lookAgain() {
    m_piper.clear();
    for (const QString &name : std::as_const(m_places.piper)) {
        const QString program = QStandardPaths::findExecutable(name);
        // Another program is called piper too: one for mice, in Python.
        if (program.isEmpty() || (QFileInfo(program).fileName() == "piper" && QFile::exists("/usr/share/piper/piper.gresource")))
            continue;
        m_piper = program;
        break;
    }
    m_espeak = QStandardPaths::findExecutable(m_places.espeak);
    m_player = QStandardPaths::findExecutable(m_places.player);
    m_codex = QStandardPaths::findExecutable(m_places.codex);
    m_here = !m_espeak.isEmpty() || (!m_piper.isEmpty() && !m_player.isEmpty() && !voiceFor({}).isEmpty());
    m_resting.stop();
    judge();
}

void Speaker::follow(const Settings *settings) {
    const auto adjust = [this, settings] {
        setLanguage(settings->speechLanguage());
        // The words of an answer only go to OpenAI when they came from there.
        m_answersFromCodex = settings->provider() == "codex" && settings->consented("codex");
        m_chosen = settings->voice();
        judge();
    };
    connect(settings, &Settings::changed, this, adjust);
    adjust();
}

bool Speaker::hasCodex() const { return m_answersFromCodex && SoundLink::isBuiltIn() && !m_codex.isEmpty() && !m_player.isEmpty(); }

void Speaker::judge() {
    if (m_voice && (!hasCodex() || m_voice->options().voice != m_chosen)) {
        const bool early = m_awaited;
        if (early)
            stop();
        m_voice->disconnect(this);
        std::exchange(m_voice, nullptr)->deleteLater();
        if (early)
            emit unheard();
    }
    QVariantList voices;
    if (hasCodex()) {
        for (const QString &name : CodexVoice::voices())
            voices << QVariantMap{{"id", name}, {"name", tr("ChatGPT: %1").arg(name.left(1).toUpper() + name.mid(1))}};
        if (m_here || m_chosen == "here")
            voices << QVariantMap{{"id", "here"}, {"name", tr("A voice on this PC")}};
    }
    const bool available = m_here || usesCodex();
    if (available == m_available && voices == m_voices)
        return;
    m_available = available;
    m_voices = voices;
    emit availableChanged();
}

CodexVoice *Speaker::codexVoice() {
    if (m_voice)
        return m_voice;
    m_voice = new CodexVoice({m_codex, m_chosen, m_places.patience, m_places.idle}, this);
    connect(m_voice, &CodexVoice::heard, this, [this](const QByteArray &samples) {
        m_begun = true;
        m_transcript = m_voice->said();
        if (m_playing)
            m_playing->write(samples);
    });
    // It has been said when the player has played all of it.
    connect(m_voice, &CodexVoice::finished, this, [this] {
        m_awaited = false;
        m_transcript = m_voice->said();
        if (m_playing)
            m_playing->closeWriteChannel();
    });
    connect(m_voice, &CodexVoice::failed, this, &Speaker::codexFailed);
    connect(m_voice, &CodexVoice::noted, this, &Speaker::noted);
    return m_voice;
}

void Speaker::getReady() {
    if (usesCodex())
        codexVoice()->getReady();
}

void Speaker::codexFailed(const QString &why, bool lasting) {
    emit noted(QStringLiteral("ChatGPT's voice didn't work: ") + why);
    if (lasting) {
        m_resting.start();
        judge();
    }
    if (!std::exchange(m_awaited, false))
        return;
    if (m_here && !m_begun && sayHere())
        return;
    stop();
    emit unheard();
}

// A voice is a file such as nl_NL-mls-medium.onnx, with its details in one next
// to it. Without a language any voice will do, one for English first.
QString Speaker::voiceFor(const QString &language) const {
    QString any;
    for (const QString &folder : m_places.voices) {
        QStringList names;
        const QDir top(folder);
        for (const QString &name : top.entryList({"*.onnx"}, QDir::Files, QDir::Name))
            names << top.filePath(name);
        // The way they are laid out where they are published: nl/nl_NL/mls/medium.
        for (const QString &path : top.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
            if (path.section('_', 0, 0) == language || language.isEmpty())
                for (QStringList below{top.filePath(path)}; !below.isEmpty();) {
                    const QDir at(below.takeFirst());
                    for (const QString &name : at.entryList({"*.onnx"}, QDir::Files, QDir::Name))
                        names << at.filePath(name);
                    for (const QString &name : at.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Name))
                        if (at.path().count('/') < top.path().count('/') + 4)
                            below << at.filePath(name);
                }
        for (const QString &file : std::as_const(names)) {
            if (!QFile::exists(file + ".json"))
                continue;
            const QString speaks = file.section('/', -1).section('_', 0, 0);
            if (speaks == language)
                return file;
            if (language.isEmpty() && (any.isEmpty() || speaks == "en"))
                any = file;
        }
    }
    return any;
}

void Speaker::setSpeaking(bool speaking) {
    if (m_speaking == speaking)
        return;
    m_speaking = speaking;
    emit speakingChanged();
}

void Speaker::say(const QString &markdown, bool here) {
    stop();
    QString text = aloud(markdown);
    if (text.isEmpty() || !(here ? m_here : available()))
        return;
    if (text.size() > mostSaid) {
        // Up to the end of a sentence; the rest is on the screen.
        const qsizetype end = text.lastIndexOf(QRegularExpression("[.!?] "), mostSaid);
        text = text.left(end > 100 ? end + 1 : mostSaid);
    }
    m_words = text;
    m_transcript.clear();
    m_failed.clear();
    if (here || !usesCodex()) {
        // Whoever said that there is a voice may have been right only then.
        if (!sayHere())
            QMetaObject::invokeMethod(this, &Speaker::unheard, Qt::QueuedConnection);
        return;
    }
    m_awaited = true;
    m_begun = false;
    startPlayer(SoundLink::rate);
    setSpeaking(true);
    codexVoice()->say(text);
}

// What it is given goes straight on, so that the first words are heard while the
// last are still to come. The name is how the microphone tells it from somebody
// else's sound.
void Speaker::startPlayer(int rate) {
    m_playing = new QProcess(this);
    tie(m_playing);
    connect(m_playing, &QProcess::finished, this, [this, player = m_playing] { finished(player); });
    connect(m_playing, &QProcess::errorOccurred, this, [this, player = m_playing](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finished(player);
    });
    m_playing->start(m_player, {"--raw", "--rate", QString::number(rate), "--channels", "1", "--format", "s16", "--media-role", "Notification",
                                  "--properties", "{ \"node.name\": \"omargo-voice\" }", "-"});
}

bool Speaker::sayHere() {
    const QString &text = m_words, guessed = languageOf(text), language = guessed.isEmpty() ? m_language : guessed;
    const bool person = !m_piper.isEmpty() && !m_player.isEmpty() && m_piper != m_failed, machine = !m_espeak.isEmpty() && m_espeak != m_failed;
    QString voice = person ? voiceFor(language.isEmpty() ? "en" : language) : QString();
    // A machine that can speak the language beats a person who can't.
    if (person && voice.isEmpty() && !machine)
        voice = voiceFor({});
    if (voice.isEmpty() && !machine)
        return false;
    drop();
    m_start.clear();
    m_rate = 0;
    m_maker = new QProcess(this);
    tie(m_maker);
    connect(m_maker, &QProcess::readyReadStandardOutput, this, &Speaker::play);
    connect(m_maker, &QProcess::finished, this, [this, maker = m_maker] { finished(maker); });
    connect(m_maker, &QProcess::errorOccurred, this, [this, maker = m_maker](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finished(maker);
    });
    m_maker->setStandardErrorFile(QProcess::nullDevice());
    if (!voice.isEmpty()) {
        QFile about(voice + ".json");
        m_rate = about.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(about.readAll())["audio"]["sample_rate"].toInt(22050) : 22050;
        m_maker->start(m_piper, {"--model", voice, "--output-raw"});
    } else {
        // Without a player it plays it by itself.
        m_maker->start(m_espeak, (m_player.isEmpty() ? QStringList() : QStringList{"--stdout"}) + QStringList{"-v", language.isEmpty() ? "en" : language, "-s", "165", "--stdin"});
    }
    setSpeaking(true);
    m_maker->write(text.toUtf8() + '\n');
    m_maker->closeWriteChannel();
    return true;
}

// There is a player from the first sample on: one that never gets any would end as
// if all had been said.
void Speaker::play() {
    QByteArray sound = m_maker->readAllStandardOutput();
    if (!m_playing) {
        if (m_maker->program() == m_espeak) {
            m_start += sound;
            const qsizetype begin = samplesIn(m_start, &m_rate);
            sound = begin < 0 ? QByteArray() : m_start.mid(begin);
        }
        if (sound.isEmpty() || m_player.isEmpty())
            return;
        m_start.clear();
        startPlayer(m_rate);
    }
    if (m_playing)
        m_playing->write(sound);
}

void Speaker::finished(QProcess *process) {
    if (process == m_maker)
        play();
    if (process != m_maker && process != m_playing)
        return;
    const auto broke = [](const QProcess *one) {
        return one && one->state() == QProcess::NotRunning && (one->error() == QProcess::FailedToStart || one->exitStatus() != QProcess::NormalExit || one->exitCode() != 0);
    };
    if (process == m_maker) {
        const bool failed = broke(m_maker) || (!m_playing && !m_player.isEmpty());
        // The other voice says all of it, once. Sound is made a lot quicker than it is
        // played, so of one that breaks off hardly anything was heard yet.
        if (failed && m_failed.isEmpty()) {
            m_failed = m_maker->program();
            emit noted(QStringLiteral("A voice on this PC didn't work: ") + QFileInfo(m_failed).fileName());
            if (sayHere())
                return;
        }
        // It has been said when the player has played all of it.
        if (m_playing)
            return m_playing->closeWriteChannel();
    }
    // A player that ends before the voice does hasn't played all of it either.
    const bool early = m_awaited || broke(m_maker) || broke(m_playing) || (m_maker && !m_player.isEmpty() && (!m_playing || m_maker->state() != QProcess::NotRunning));
    stop();
    if (early)
        emit unheard();
}

void Speaker::stop() {
    m_awaited = false;
    if (m_voice)
        m_voice->stop();
    drop();
    setSpeaking(false);
}

void Speaker::drop() {
    for (QProcess *process : {std::exchange(m_maker, nullptr), std::exchange(m_playing, nullptr)}) {
        if (!process)
            continue;
        process->disconnect();
        if (process->state() == QProcess::NotRunning) {
            process->deleteLater();
            continue;
        }
        connect(process, &QProcess::finished, process, &QObject::deleteLater);
        connect(process, &QProcess::errorOccurred, process, [process](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart)
                process->deleteLater();
        });
        process->kill();
    }
}

QString Speaker::aloud(const QString &markdown) {
    static const QRegularExpression code("```.*?(```|$)", QRegularExpression::DotMatchesEverythingOption), picture("!\\[([^\\]]*)\\]\\([^)]*\\)"),
        link("\\[([^\\]]*)\\]\\([^)]*\\)"), address("<?\\bhttps?://([^\\s/>)]+)[^\\s>)]*>?"), table("^\\s*\\|.*$", QRegularExpression::MultilineOption),
        line("^\\s*([-*_]\\s*){3,}$", QRegularExpression::MultilineOption),
        start("^\\s*(#{1,6}|>|[-*+]|\\d+[.)])\\s+", QRegularExpression::MultilineOption), tag("</?[a-zA-Z][^>\\n]{0,40}>"),
        noStop = unicode("([\\p{L}\\p{N})\"'’”])[ \\t]*\\n+\\s*(?=\\S)"), around("(\\*\\*|__|~~|[*`])"), under = unicode("(?<![\\p{L}\\p{N}])_|_(?![\\p{L}\\p{N}])");
    static const QRegularExpression pictographs = unicode("[\\x{2190}-\\x{2BFF}\\x{1F000}-\\x{1FAFF}\\x{FE0F}\\x{200D}]");
    QString text = markdown;
    text.replace(code, "\n").replace(picture, "\\1").replace(link, "\\1").replace(address, "\\1").remove(table).remove(line).remove(start).remove(tag).remove(around).remove(under);
    text.remove(pictographs);
    // An item in a list gets the pause that a line break is on the screen.
    text = text.trimmed().replace(noStop, "\\1. ");
    return text.simplified();
}

bool Speaker::isForReading(const QString &markdown) {
    static const QRegularExpression some("```|^\\s*\\||\\]\\(|https?://|^\\s*\\d+[.)]\\s.*\\n(.*\\n)*\\s*\\d+[.)]\\s", QRegularExpression::MultilineOption);
    return markdown.size() > 320 || markdown.count(QRegularExpression("^\\s*[-*+]\\s", QRegularExpression::MultilineOption)) > 3 || some.match(markdown).hasMatch();
}

// The small words that every sentence is full of give it away.
QString Speaker::languageOf(const QString &text) {
    static const QHash<QString, QSet<QString>> common = [] {
        QHash<QString, QSet<QString>> all;
        const auto add = [&all](const char *language, const char *words) {
            const QStringList list = QString::fromUtf8(words).split(' ');
            all.insert(language, QSet<QString>(list.begin(), list.end()));
        };
        add("en", "the and is are was of to it you that this with for have has not on i your what which will can there done opened it's "
                  "a an in do does did or no yes me my we be so as but if at by from don would could should please okay");
        add("nl", "de het een en is van ik je dat niet met op voor zijn er maar ook wat naar heb hebt staat nu deze dit kan wil jouw geopend klaar gedaan "
                  "in te om aan uit bij dan als of ja nee geen mijn me we hij ze moet kun wel nog al zo hier daar die oké graag");
        add("de", "der die das und ist ich nicht ein eine mit auf für zu den dem es sie wir auch habe hat jetzt kann von sind geöffnet fertig");
        add("fr", "le la les et est un une des je pas que pour dans vous il elle sur avec ce cette du sont au ouvert j'ai c'est");
        add("es", "el la los las y es un una de que no en por para con se lo está su del al he son más abierto listo");
        add("it", "il la gli e è un una di che non per con sono ho del della si questo aperto fatto nel");
        add("pt", "o a os as e é um uma de que não em por para com se está do da no na você foi são aberto pronto");
        return all;
    }();
    QString best;
    int most = 1, second = 0;
    const QStringList words = wordsOf(text);
    for (auto one = common.cbegin(); one != common.cend(); ++one) {
        int count = 0;
        for (const QString &word : words)
            count += one->contains(word);
        if (count > most) {
            second = best.isEmpty() ? 0 : most;
            most = count;
            best = one.key();
        } else {
            second = std::max(second, count);
        }
    }
    return most > second ? best : QString();
}

// A "yes" that is in the text can still be the user's, but not one that the voice
// came up with itself.
bool Speaker::mayHaveSaid(const QString &heard) const {
    if (isEcho(heard, m_words + ' ' + m_transcript))
        return true;
    const QStringList words = wordsOf(heard), text = wordsOf(m_words), said = wordsOf(m_transcript);
    return std::all_of(words.begin(), words.end(), [&](const QString &word) { return said.contains(word) && !text.contains(word); });
}

bool Speaker::isEcho(const QString &heard, const QString &said) {
    const QStringList words = wordsOf(heard), all = wordsOf(said);
    if (words.isEmpty())
        return true;
    const QSet<QString> known(all.begin(), all.end());
    const auto same = std::count_if(words.begin(), words.end(), [&](const QString &word) { return known.contains(word); });
    // A word or two may well be the user, who says "stop" to "I'll stop there".
    if (words.size() < 3)
        return (' ' + all.join(' ') + ' ').contains(' ' + words.join(' ') + ' ') && !QStringList{"stop", "yes", "no", "ja", "nee", "wacht", "wait"}.contains(words.first());
    return same * 10 >= words.size() * 7;
}
