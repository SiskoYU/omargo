#include "learned.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>

namespace {

constexpr int most = 300;
constexpr QFile::Permissions onlyMe = QFile::ReadOwner | QFile::WriteOwner;

// "The notes" and "my notes" are one name.
QString keyOf(const QString &name) {
    static const QRegularExpression article("^(the|a|an|my|our|de|het|een|mijn|onze|ons) ");
    return name.toLower().simplified().remove(article);
}

// An address with a search or a session in it is about one moment.
bool isPlain(const QString &opens) {
    if (opens.isEmpty() || opens.size() > 300)
        return false;
    if (opens.endsWith(".desktop"))
        return !opens.contains('/');
    if (opens.startsWith('/'))
        return QDir::cleanPath(opens) == opens;
    const QUrl address(opens, QUrl::StrictMode);
    return address.isValid() && (address.scheme() == "https" || address.scheme() == "http") && !address.host().isEmpty()
        && address.userInfo().isEmpty() && !address.hasQuery() && !address.hasFragment();
}

} // namespace

// An app that is installed is safe to believe at once. A web address came from
// an AI that was looking at a screen anybody can put words on, so that has to
// come out the same twice.
bool Learned::Meaning::sure() const { return times >= (opens.endsWith(".desktop") ? 1 : 2); }

Learned::Learned(const QString &file, QObject *parent) : QObject(parent), m_file(file) {
    if (m_file.isEmpty())
        m_file = QStandardPaths::writableLocation(QStandardPaths::GenericStateLocation) + "/omargo/learned.json";
    QFile in(m_file);
    if (!in.open(QIODevice::ReadOnly))
        return;
    const QJsonObject names = QJsonDocument::fromJson(in.read(1024 * 1024)).object();
    for (auto name = names.begin(); name != names.end(); ++name) {
        const QJsonObject kept = name.value().toObject();
        const Meaning meaning{name.key(), kept["opens"].toString(), kept["times"].toInt(1)};
        // It is a file anybody can write in, so it is read like one.
        if (lasts(meaning.name) && isPlain(meaning.opens))
            m_meanings.insert(keyOf(meaning.name), meaning);
    }
}

bool Learned::lasts(const QString &name) {
    static const QRegularExpression passing(
        "\\b(and|then|en|dan|daarna|this|that|these|those|it|here|there|first|last|latest|newest|new|recent|next|previous|other|another|today|tomorrow|yesterday|today's"
        "|in|on|with|without|from|as|or|op|met|zonder|van|uit|als|of"
        "|page|link|result|results|file|image|picture|attachment|email|message"
        "|deze|dit|die|dat|hier|daar|eerste|laatste|nieuwste|nieuwe|nieuw|recente|volgende|vorige|andere|ander|vandaag|morgen|gisteren"
        "|pagina|resultaat|resultaten|bestand|afbeelding|plaatje|bijlage|bericht)\\b",
        QRegularExpression::UseUnicodePropertiesOption);
    static const QRegularExpression words("^[\\p{L}\\p{N}][\\p{L}\\p{N} .'’&+-]+$");
    const QString key = keyOf(name);
    return key.size() <= 50 && key.count(' ') <= 4 && words.match(key).hasMatch() && !passing.match(key).hasMatch();
}

QString Learned::find(const QString &name) const {
    const Meaning meaning = m_enabled ? m_meanings.value(keyOf(name)) : Meaning();
    return meaning.sure() ? meaning.opens : QString();
}

bool Learned::learn(const QString &name, const QString &opens) {
    if (!m_enabled || !lasts(name) || !isPlain(opens) || (opens.startsWith('/') && !QFileInfo(opens).isDir()))
        return false;
    const QString key = keyOf(name);
    if (!m_meanings.contains(key) && m_meanings.size() >= most)
        return false;
    Meaning &meaning = m_meanings[key];
    meaning.times = meaning.opens == opens ? qMin(meaning.times + 1, 1000) : 1;
    meaning.name = name.simplified();
    meaning.opens = opens;
    const bool sure = meaning.sure();
    save();
    return sure;
}

QVariantList Learned::names() const {
    QList<Meaning> all = m_meanings.values();
    std::sort(all.begin(), all.end(), [](const Meaning &a, const Meaning &b) { return a.name.localeAwareCompare(b.name) < 0; });
    QVariantList found;
    for (const Meaning &meaning : std::as_const(all))
        if (meaning.sure())
            found << QVariantMap{{"name", meaning.name}, {"opens", meaning.opens}};
    return found;
}

void Learned::forget(const QString &name) {
    if (m_meanings.remove(keyOf(name)))
        save();
}

void Learned::clear() {
    if (m_meanings.isEmpty())
        return;
    m_meanings.clear();
    save();
}

void Learned::save() {
    QJsonObject names;
    for (const Meaning &meaning : std::as_const(m_meanings))
        names[meaning.name] = QJsonObject{{"opens", meaning.opens}, {"times", meaning.times}};
    QDir().mkpath(QFileInfo(m_file).absolutePath(), onlyMe | QFile::ExeOwner);
    QSaveFile file(m_file);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(names).toJson()) < 0 || !file.setPermissions(onlyMe) || !file.commit())
        qWarning("omargo: %s: %s", qPrintable(m_file), qPrintable(file.errorString()));
    emit changed();
}
