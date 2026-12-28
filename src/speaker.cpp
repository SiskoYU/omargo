#include "speaker.h"

#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <csignal>
#include <sys/prctl.h>
#include <unistd.h>
#include <utility>

namespace {

// More than this is read a lot quicker than it is listened to.
constexpr int mostSaid = 600;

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

} // namespace

Speaker::Places Speaker::usual() {
    Places places;
    const QString data = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    places.voices = {data + "/omargo/voices", data + "/piper-voices", data + "/piper", "/usr/share/piper-voices"};
    return places;
}

Speaker::Speaker(const Places &places, QObject *parent) : QObject(parent), m_places(places) { lookAgain(); }

Speaker::~Speaker() {
    for (QProcess *process : findChildren<QProcess *>()) {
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
    const bool available = !m_espeak.isEmpty() || (!m_piper.isEmpty() && !m_player.isEmpty() && !voiceFor({}).isEmpty());
    if (std::exchange(m_available, available) != available)
        emit availableChanged();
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

void Speaker::say(const QString &markdown) {
    stop();
    QString text = aloud(markdown);
    if (text.isEmpty() || !available())
        return;
    if (text.size() > mostSaid) {
        // Up to the end of a sentence; the rest is on the screen.
        const qsizetype end = text.lastIndexOf(QRegularExpression("[.!?] "), mostSaid);
        text = text.left(end > 100 ? end + 1 : mostSaid);
    }
    m_words = text;

    const QString guessed = languageOf(text), language = guessed.isEmpty() ? m_language : guessed;
    QString voice = m_piper.isEmpty() || m_player.isEmpty() ? QString() : voiceFor(language.isEmpty() ? "en" : language);
    // A machine that can speak the language beats a person who can't.
    if (voice.isEmpty() && m_espeak.isEmpty())
        voice = voiceFor({});
    m_maker = new QProcess(this);
    tie(m_maker);
    connect(m_maker, &QProcess::errorOccurred, this, [this, maker = m_maker](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finished(maker);
    });
    const QStringList machine{"-v", language.isEmpty() ? "en" : language, "-s", "165", "--stdin"};
    if (voice.isEmpty() && m_player.isEmpty()) {
        connect(m_maker, &QProcess::finished, this, [this, maker = m_maker] { finished(maker); });
        m_maker->start(m_espeak, machine);
    } else {
        // What it makes goes straight on to the player, so that the first words
        // are heard while it works on the last. The name is how the microphone
        // tells it from somebody else's sound.
        QFile about(voice + ".json");
        const int rate = about.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(about.readAll())["audio"]["sample_rate"].toInt(22050) : 22050;
        m_playing = new QProcess(this);
        tie(m_playing);
        connect(m_playing, &QProcess::finished, this, [this, player = m_playing] { finished(player); });
        connect(m_playing, &QProcess::errorOccurred, this, [this, player = m_playing](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart)
                finished(player);
        });
        m_maker->setStandardOutputProcess(m_playing);
        m_playing->start(m_player, {"--raw", "--rate", QString::number(rate), "--channels", "1", "--format", "s16", "--media-role", "Notification",
                                      "--properties", "{ \"node.name\": \"omargo-voice\" }", "-"});
        if (voice.isEmpty())
            m_maker->start(m_espeak, QStringList{"--stdout"} + machine);
        else
            m_maker->start(m_piper, {"--model", voice, "--output-raw"});
    }
    m_maker->setStandardErrorFile(QProcess::nullDevice());
    setSpeaking(true);
    m_maker->write(text.toUtf8() + '\n');
    m_maker->closeWriteChannel();
}

void Speaker::finished(QProcess *process) {
    if (process == m_maker || process == m_playing)
        stop();
}

void Speaker::stop() {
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
    setSpeaking(false);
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
        add("en", "the and is are was of to it you that this with for have has not on i your what which will can there done opened it's");
        add("nl", "de het een en is van ik je dat niet met op voor zijn er maar ook wat naar heb hebt staat nu deze dit kan wil jouw geopend klaar gedaan");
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
