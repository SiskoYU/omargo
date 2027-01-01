#include "debuglog.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QSysInfo>
#include <QThreadPool>

#include <algorithm>
#include <tuple>
#include <utility>
#include <pwd.h>
#include <unistd.h>

namespace {

constexpr QFile::Permissions onlyMe = QFile::ReadOwner | QFile::WriteOwner;
constexpr int longestWords = 300;
constexpr int mostKeptOut = 1000;
// Shorter than this it is as good as any word, and stands in every other line.
constexpr int shortest = 3;
// A longer text may be quoted in part: this much of it is enough to know it by.
constexpr int enough = 16;

// So many letters of it in whole words are no accident.
constexpr int enoughWords = 12;
constexpr qsizetype mostRuns = 200000;

const QString usual = QStringLiteral("omargo-debug-*.log");

QRegularExpression pattern(const char *text) {
    const QRegularExpression made(QString::fromUtf8(text), QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    Q_ASSERT(made.isValid());
    return made;
}

bool isPartOfWord(QChar character) { return character.isLetterOrNumber() || character == '_'; }

// The first words from each word on that have enough letters together, and where
// they are in the text.
struct Run {
    size_t key;
    qsizetype from, to;
};
QList<Run> runsIn(const QString &text) {
    struct Piece {
        QString letters;
        qsizetype from, to;
    };
    QList<Piece> pieces;
    for (qsizetype at = 0; at < text.size();) {
        if (!isPartOfWord(text[at])) {
            ++at;
            continue;
        }
        const qsizetype from = at;
        while (at < text.size() && isPartOfWord(text[at]))
            ++at;
        pieces << Piece{text.mid(from, at - from).toCaseFolded(), from, at};
    }
    QList<Run> runs;
    for (qsizetype i = 0; i < pieces.size(); ++i) {
        QString joined;
        qsizetype letters = 0, last = i;
        for (; last < pieces.size() && letters < enoughWords; ++last) {
            joined += pieces[last].letters + ' ';
            letters += pieces[last].letters.size();
        }
        if (letters < enoughWords)
            break;
        runs << Run{qHash(joined), pieces[i].from, pieces[last - 1].to};
    }
    return runs;
}

QString hiddenText(qsizetype letters) { return QStringLiteral("‹%1 letters›").arg(letters); }

// What the user and this PC are called: a log that is shared needn't tell.
const QStringList &ownNames() {
    static const QStringList all = [] {
        QStringList names;
        const auto add = [&names](const QString &name) {
            static const QStringList anyone{"root", "user", "admin", "guest", "home", "omarchy", "arch", "linux", "localhost", "omargo", "test", "build"};
            if (name.size() >= shortest && !anyone.contains(name, Qt::CaseInsensitive) && !names.contains(name, Qt::CaseInsensitive))
                names << name;
        };
        if (const passwd *me = getpwuid(geteuid())) {
            const QString whole = QString::fromLocal8Bit(me->pw_gecos).section(',', 0, 0).simplified();
            add(whole);
            for (const QString &part : whole.split(' '))
                add(part);
            add(QString::fromLocal8Bit(me->pw_name));
        }
        add(QSysInfo::machineHostName());
        // "Ann Lee" before "Ann".
        std::stable_sort(names.begin(), names.end(), [](const QString &one, const QString &other) { return one.size() > other.size(); });
        return names;
    }();
    return all;
}

} // namespace

DebugLog::DebugLog(const QString &folder, qint64 most, QObject *parent)
    : QObject(parent), m_folder(folder.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::GenericStateLocation) + "/omargo/debug" : folder), m_most(most) {
    if (const QStringList all = files(); !all.isEmpty())
        m_path = m_folder + '/' + all.last();
    // A PC that freezes takes along what isn't on the disk yet, and by itself that can be
    // the last half a minute: just what somebody wants to read then. It takes a moment,
    // so that is for another thread.
    m_toDisk.setSingleShot(true);
    m_toDisk.setInterval(500);
    connect(&m_toDisk, &QTimer::timeout, this, [this] {
        QThreadPool::globalInstance()->start([path = m_path] {
            if (QFile file(path); file.open(QIODevice::ReadOnly))
                ::fdatasync(file.handle());
        });
    });
}

DebugLog::~DebugLog() {
    if (m_on)
        close(QStringLiteral("Omargo quit."));
}

QString DebugLog::place() const {
    const QString home = QDir::homePath();
    return m_path.startsWith(home + '/') ? '~' + m_path.mid(home.size()) : m_path;
}

// The oldest first, by their names: when they were made, and a number when there
// were more in that second.
QStringList DebugLog::files() const {
    static const QRegularExpression parts("^omargo-debug-([\\d-]{17})(?:-(\\d+))?\\.log$");
    QList<std::tuple<QString, int, QString>> known;
    for (const QString &name : QDir(m_folder).entryList({usual}, QDir::Files))
        if (const auto found = parts.match(name); found.hasMatch())
            known.append({found.captured(1), found.captured(2).toInt(), name});
    std::sort(known.begin(), known.end());
    QStringList names;
    for (const auto &[when, number, name] : std::as_const(known))
        names << name;
    return names;
}

void DebugLog::set(bool on, const QStringList &about) {
    const QStringList before = std::exchange(m_about, about);
    if (on == m_on) {
        for (const QString &line : about)
            if (!before.contains(line))
                add(You, QStringLiteral("changed how it is set up: %1"), {line});
        return;
    }
    if (!on) {
        close(QStringLiteral("The debug log was turned off."));
        m_on = false;
        m_problem.clear();
        emit changed();
        return;
    }
    m_number = m_marked = 0;
    m_step = m_request = m_answer = {};
    m_earlier = {};
    m_keptOut.clear();
    m_runs.clear();
    m_olderRuns.clear();
    m_since.start();
    m_on = true;
    open(about);
    emit changed();
    emit markedChanged();
}

void DebugLog::open(const QStringList &top) {
    const QDateTime now = QDateTime::currentDateTime();
    QDir().mkpath(m_folder, onlyMe | QFile::ExeOwner);
    QFile::setPermissions(m_folder, onlyMe | QFile::ExeOwner);
    const QString name = m_folder + "/omargo-debug-" + now.toString("yyyy-MM-dd-HHmmss");
    QString path = name + ".log";
    // After the last of this second, and not in the place of one that went.
    const QString last = m_folder + '/' + files().value(files().size() - 1);
    if (last.startsWith(name))
        path = QStringLiteral("%1-%2.log").arg(name).arg(qMax(1, last.mid(name.size() + 1).section('.', 0, 0).toInt()) + 1);
    m_path = path;
    m_size = 0;
    m_day = now.toString("yyyy-MM-dd");
    m_problem.clear();
    put(QStringLiteral("Omargo debug log\n"
                       "Started %1\n%2\n\n"
                       "Omargo made this because its debug log is on. It is only on this PC, and nothing sends it anywhere.\n"
                       "READ IT BEFORE YOU SHARE IT, and take out what others needn't know: it is plain text.\n"
                       "  In it:     what you asked, the beginning of the answers, the names of the buttons and apps that were used, and why something didn't work.\n"
                       "  Left out:  pictures, and as far as Omargo can tell what was typed, what is in a field, what was said to somebody else, which app is private, and\n"
                       "             what looks like a password, a key, an address or a number. ‹24 letters› is where something was left out. It can't catch everything.\n"
                       "Where you said that something was wrong there is a line with MARK and a number, and which step it is about.\n\n")
            .arg(now.toOffsetFromUtc(now.offsetFromUtc()).toString(Qt::ISODate), top.join('\n')));
    // Never this one, whatever the clock has done since the others were made.
    QStringList others = files();
    others.removeOne(QFileInfo(path).fileName());
    while (others.size() >= keptFiles)
        QFile::remove(m_folder + '/' + others.takeFirst());
}

void DebugLog::close(const QString &why) {
    if (!m_problem.isEmpty())
        return;
    put(QStringLiteral("\nEnded %1. %2\n").arg(QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss"), why));
}

// Each time a write of its own, so that all of it is there after a crash.
void DebugLog::put(const QString &lines) {
    QFile file(m_path);
    const QByteArray text = lines.toUtf8();
    const bool written = file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Unbuffered, onlyMe) && file.write(text) == text.size();
    m_size += text.size();
    if (written && !m_toDisk.isActive())
        m_toDisk.start();
    const QString problem = written ? QString() : tr("Omargo can't write the debug log: %1").arg(file.errorString());
    if (problem == m_problem)
        return;
    m_problem = problem;
    emit changed();
}

QString DebugLog::cleaned(const QString &words) const {
    // The mark of a new line can't be made to look like one of its own.
    QString text = words.simplified();
    for (const QString &hidden : m_keptOut) {
        const QString known = hidden.left(hidden.size() > 2 * enough ? enough : hidden.size());
        for (qsizetype at = 0; (at = text.indexOf(known, at, Qt::CaseInsensitive)) >= 0;) {
            qsizetype end = at + known.size();
            for (qsizetype next = known.size(); next < hidden.size() && end < text.size() && text[end].toCaseFolded() == hidden[next].toCaseFolded(); ++next)
                ++end;
            const bool inWord = (at > 0 && isPartOfWord(text[at - 1]) && isPartOfWord(text[at])) || (end < text.size() && isPartOfWord(text[end]) && isPartOfWord(text[end - 1]));
            if (inWord && known.size() == hidden.size()) {
                at = end;
                continue;
            }
            const QString instead = hiddenText(end - at);
            text.replace(at, end - at, instead);
            at += instead.size();
        }
    }
    text = withoutParts(text);
    // After what is kept out, which can have the name of an app in it.
    if (!m_unnamed.isEmpty())
        text.replace(m_unnamedPattern, "‹private app›");
    text = withoutSecrets(text);
    if (text.size() > longestWords)
        text = text.left(longestWords) + QStringLiteral("… (%1 letters)").arg(text.size());
    return text;
}

QString DebugLog::withoutParts(const QString &text) const {
    if (m_runs.isEmpty() && m_olderRuns.isEmpty())
        return text;
    QString rest;
    qsizetype done = 0, from = -1, to = -1;
    const auto hide = [&] {
        if (from < 0)
            return;
        rest += text.mid(done, from - done) + hiddenText(to - from);
        done = to;
    };
    for (const Run &run : runsIn(text)) {
        if (!m_runs.contains(run.key) && !m_olderRuns.contains(run.key))
            continue;
        if (from < 0 || run.from > to) {
            hide();
            from = run.from;
        }
        to = run.to;
    }
    hide();
    return rest + text.mid(done);
}

void DebugLog::neverName(const QStringList &apps) {
    if (apps == m_unnamed)
        return;
    m_unnamed = apps;
    // "Proton Pass", "proton-pass" and "ProtonPass" are one app.
    static const QStringList general{"desktop", "app", "application", "client", "main"};
    QStringList ways;
    for (const QString &app : apps) {
        QStringList letters;
        for (const QChar c : app)
            if (!c.isSpace() && c != '-' && c != '_')
                letters << QRegularExpression::escape(QString(c));
        if (const QString way = letters.join("[\\s_-]?"); letters.size() >= shortest && !general.contains(app.toLower()) && !ways.contains(way))
            ways << way;
    }
    // The longest first, or "Pass" leaves the rest of "Pass Manager".
    std::stable_sort(ways.begin(), ways.end(), [](const QString &one, const QString &other) { return one.size() > other.size(); });
    if (ways.isEmpty())
        m_unnamed.clear();
    m_unnamedPattern = QRegularExpression("(?<![\\p{L}\\p{N}])(?:" + ways.join('|') + ")(?![\\p{L}\\p{N}])",
                                          QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
}

void DebugLog::keepOut(const QString &text) {
    const QString plain = text.simplified();
    if (!m_on || plain.size() < shortest)
        return;
    if (!m_keptOut.removeOne(plain)) {
        if (m_runs.size() > mostRuns)
            m_olderRuns = std::exchange(m_runs, {});
        for (const Run &run : runsIn(plain))
            m_runs.insert(run.key);
    }
    // A long one may have a short one in it.
    const auto place = std::find_if(m_keptOut.begin(), m_keptOut.end(), [&plain](const QString &other) { return other.size() < plain.size(); });
    m_keptOut.insert(place, plain);
    if (m_keptOut.size() > mostKeptOut)
        m_keptOut.removeLast();
}

DebugLog::Entry DebugLog::write(Who who, const QString &text, const QStringList &words) {
    const QDateTime now = QDateTime::currentDateTime();
    // In one go, so that a "%1" in the words is only that.
    QString line;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const int which = text[i] == '%' && i + 1 < text.size() ? text[i + 1].digitValue() : -1;
        if (which < 1 || which > words.size()) {
            line += text[i];
            continue;
        }
        line += cleaned(words[which - 1]);
        ++i;
    }
    const Entry entry{++m_number, m_since.elapsed(), now.toString("HH:mm:ss.zzz"), line};
    if (m_size > m_most) {
        put(QStringLiteral("\nThis file is long enough. It goes on in the next one.\n"));
        open(m_about);
    }
    if (const QString day = now.toString("yyyy-MM-dd"); day != m_day) {
        m_day = day;
        put(QStringLiteral("\n— %1 —\n").arg(day));
    }
    static const char *const names[] = {"you", "omargo", "ai"};
    put(QStringLiteral("%1  %2  %3  %4\n").arg(QStringLiteral("#%1").arg(entry.number), -6).arg(entry.time, QString::fromLatin1(names[who]).leftJustified(6), line));
    return entry;
}

void DebugLog::add(Who who, const QString &text, const QStringList &words) {
    if (!m_on)
        return;
    const Entry entry = write(who, text, words);
    if (who == Ai)
        m_answer = entry;
}

void DebugLog::addStep(const QString &text, const QStringList &words) {
    if (m_on)
        m_step = write(Omargo, text, words);
}

void DebugLog::addRequest(const QString &text, const QStringList &words) {
    if (!m_on)
        return;
    m_earlier = {m_step, m_request, m_answer};
    m_request = write(You, text, words);
}

void DebugLog::mark(const QString &words, bool asked) {
    if (!m_on)
        return;
    ++m_marked;
    const qint64 now = m_since.elapsed();
    const auto about = [now](const Entry &entry) {
        return QStringLiteral("#%1 (%2, %3 s earlier): %4").arg(entry.number).arg(entry.time).arg((now - entry.at) / 1000.0, 0, 'f', 1).arg(entry.text);
    };
    put(QStringLiteral("\n==== MARK %1 ==== You said that something was wrong here.\n").arg(m_marked));
    write(You, words.isEmpty() ? QStringLiteral("pressed “Something went wrong”") : QStringLiteral("said “%1”"), {words});
    // An answer can be wrong as well, and then an earlier step has nothing to do with it.
    const Entry &step = asked ? m_earlier.step : m_step, &request = asked ? m_earlier.request : m_request, &answer = asked ? m_earlier.answer : m_answer;
    const bool onlySaid = step.number < request.number && answer.number > request.number;
    put(QStringLiteral("        It is about  %1\n").arg(onlySaid                                                ? about(answer)
                                                        : step.number > 0 && step.number > request.number ? about(step)
                                                        : request.number > 0 ? QStringLiteral("nothing that was done: Omargo did nothing since the request yet")
                                                                             : QStringLiteral("nothing in this log: nothing had been done yet")));
    if (request.number > 0)
        put(QStringLiteral("        The request  %1\n").arg(about(request)));
    put(QStringLiteral("====\n\n"));
    emit markedChanged();
}

void DebugLog::clear() {
    for (const QString &file : files())
        QFile::remove(m_folder + '/' + file);
    m_path.clear();
    if (m_on) {
        // What had to stay out before stays out.
        const QStringList about = m_about, kept = m_keptOut;
        const QSet<size_t> runs = m_runs, older = m_olderRuns;
        m_on = false;
        set(true, about);
        m_keptOut = kept;
        m_runs = runs;
        m_olderRuns = older;
        return;
    }
    emit changed();
}

QString DebugLog::complaint(const QString &said) {
    // At the beginning, for "is it true that that's not right" is a question.
    static const QRegularExpression wrong = pattern(
        "^\\W*((omargo|hey|hé|no|nope|nee|nein|non|oh|hm+|wait|stop|wacht|ho|but|maar|sorry|okay|ok|oké|well|yeah|yes|ja|nou|goed)\\b\\W*){0,3}"
        "(?<is>(that|this|it)('s| is| was|) ?(still )?(not|n't) (right|correct|good|ok|okay|what i (asked|meant|wanted|said)[a-z ]{0,8}|it)"
        "|(that|this|it) (isn't|wasn't) (right|correct|good|ok|okay|what i (asked|meant|wanted|said)( for)?|it)"
        "|(that|this|it)('s| is| was) (all )?(wrong|incorrect|a mistake)|(that|this|it) went wrong|(that|this|it) (doesn't|didn't) work|you('re| are| did)( doing)? (it |that |this )?wrong|not what i (asked|meant|wanted)( for)?|wrong"
        "|(dat|dit|het) klopt( (nog|steeds|toch|weer|echt|helemaal))* niet|klopt niet|(dat|dit|het) (is|was)( (nog|steeds|toch|weer|echt|helemaal))* (niet (goed|juist|wat ik (vroeg|bedoel|bedoelde|wilde|zei))|fout|verkeerd|mis)"
        "|(dat|dit|het) (gaat|ging) (niet goed|mis|fout|verkeerd)|(dat|dit|het) werkt( (nog|steeds|toch|weer))* niet|je (doet|deed) het (fout|verkeerd|niet goed)|fout|verkeerd"
        "|das stimmt( (noch|so|immer noch))* nicht|das (ist|war) (falsch|nicht richtig)|falsch"
        "|c'est (faux|pas (ça|bon|correct))|ce n'est pas (ça|bon|correct)"
        "|(eso|esto) (no )?está (mal|bien)|(eso|esto) no es (correcto|lo que pedí))(?![-\\w'])");
    const auto found = wrong.match(QString(said).replace(QChar(0x2019), '\'').simplified());
    if (!found.hasMatch() || found.captured("is").compare("eso está bien", Qt::CaseInsensitive) == 0 || found.captured("is").compare("esto está bien", Qt::CaseInsensitive) == 0)
        return {};
    // "Wrong window, I meant the other": one word like that is a complaint only on its own.
    static const QRegularExpression alone = pattern("^(wrong|fout|verkeerd|falsch)$");
    static const QRegularExpression ends = pattern("^\\W*($|[,.!;:–—-])");
    const QString is = found.captured("is");
    if (alone.match(is).hasMatch() && !ends.match(QString(said).simplified().mid(found.capturedEnd("is"))).hasMatch())
        return {};
    return is;
}

// What is said to be one: the word for it, what stands between, and what follows,
// which is all of it when it has quotes around it.
static QRegularExpression secret(const char *between, const char *itself) {
    return pattern(QByteArray("\\b(pass(?:word|phrase|code)?|pwd|wachtwoord|toegangscode|passwort|kennwort|mot de passe|contraseña|clave|pin(?:[ -]?code)?|cvc|cvv|secret|token|bearer|"
                              "api[ _-]?key|auth(?:orization)?)")
                       .append(between)
                       .append("(?:\"[^\"]*(?:\"|$)|“[^”]*(?:”|$)|‘[^’]*(?:’|$)|'[^']*(?:'|$)|")
                       .append(itself)
                       .append(')')
                       .constData());
}

QString DebugLog::withoutSecrets(const QString &text) {
    struct Rule {
        QRegularExpression what;
        QString instead;
    };
    static const QList<Rule> rules{
        // Who it is for, and what comes behind the "?" of a web address.
        {pattern("\\b([a-z][a-z0-9+.-]*://)[^\\s/@]+@"), "\\1‹hidden›@"},
        {pattern("\\b([a-z][a-z0-9+.-]*://[^\\s?#\"”]*)[?#][^\\s\"”]+"), "\\1?‹hidden›"},
        {pattern("[\\p{L}\\p{N}._%+-]+@[\\p{L}\\p{N}-]+(\\.[\\p{L}\\p{N}-]+)+"), "‹e-mail address›"},
        {pattern("-----BEGIN [A-Z ]+-----.*?(-----END [A-Z ]+-----|$)"), "‹key›"},
        // What is said to be one.
        {secret("\\s*=\\s*", "[^\\s\"”’']+"), "\\1 ‹hidden›"},
        // Some are a few words long, and any sign can be in one.
        {secret("(?:\\s*:\\s*|\\s+(?:is|was|to|naar|as|ist|est|es)\\s+)", "[^\\s\"”’']+(?:(?<![.!?,;])\\s+[^\\s\"”“]+){0,5}"), "\\1 ‹hidden›"},
        {secret("\\s+(?=[\"“‘']|\\S*\\d)", "[^\\s\"”’']+"), "\\1 ‹hidden›"},
        // Known shapes of keys, and anything long that no language has as a word.
        {pattern("\\b(sk|pk|rk|gh[pousr]|github_pat|glpat|xox[a-z]|hf|gsk|AKIA|ASIA|AIza|ya29|eyJ)[-_.]?[A-Za-z0-9_\\-.]{12,}"), "‹key›"},
        {pattern("\\b[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12}\\b"), "‹key›"},
        {pattern("(?<![\\p{L}\\p{N}])(?=\\p{L}*\\d)(?=\\d*\\p{L})[A-Za-z0-9]{16,}[=]{0,2}(?![\\p{L}\\p{N}])"), "‹key›"},
        // Bank accounts, cards, telephones, dates of birth, and codes that were sent.
        {pattern("\\b[A-Z]{2}\\d{2}( ?[A-Z0-9]{4}){2,7}( ?[A-Z0-9]{1,4})?\\b"), "‹number›"},
        {pattern("(?<![\\p{L}\\p{N}])\\+?\\(?\\d(?:[ ().\\-/]{0,2}\\d){5,}(?![\\p{N}])"), "‹number›"},
    };
    QString plain = text;
    if (const QString home = QDir::homePath(); home.size() > 1)
        plain.replace(home, "~");
    // Of somebody else, or of this user by another road.
    static const QRegularExpression homes = pattern("/home/[^/\\s\"”]+");
    plain.replace(homes, "~");
    for (const Rule &rule : rules)
        plain.replace(rule.what, rule.instead);
    static const QList<QRegularExpression> names = [] {
        QList<QRegularExpression> all;
        for (const QString &name : ownNames())
            all << QRegularExpression("(?<![\\p{L}\\p{N}])" + QRegularExpression::escape(name) + "(?![\\p{L}\\p{N}])", QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
        return all;
    }();
    for (const QRegularExpression &name : names)
        plain.replace(name, "‹name›");
    return plain;
}
