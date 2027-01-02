#include "settings.h"

#include "codexvoice.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>

#include <functional>
#include <utility>

namespace {

const QJsonObject &defaults() {
    static const QJsonObject values{
        {"provider", ""},
        {"shortcut", "SUPER + ALT + O"},
        {"view", "screen"},
        {"confirm", "risky"},
        {"speed", "balanced"},
        {"asksToClose", true},
        {"checks", true},
        {"startsEarly", true},
        {"instructions", ""},
        // Password managers and key tools. Whatever is in them is nobody's
        // business, least of all a model's.
        {"privateApps", QJsonArray{"1password", "com.onepassword.OnePassword", "org.keepassxc.KeePassXC", "Bitwarden",
                                   "com.bitwarden.desktop", "org.gnome.seahorse.Application", "Proton Pass", "Enpass",
                                   "dashlane", "pinentry-qt", "gcr-prompter", "polkit-gnome-authentication-agent-1"}},
        {"cookies", ""},
        {"speechLanguage", ""},
        {"speechModel", ""},
        {"decides", ""},
        {"glances", false},
        {"talking", "always"},
        {"hearing", "ai"},
        {"speaks", true},
        {"voice", CodexVoice::voices().constFirst()},
        {"startAtLogin", false},
        {"keepLog", true},
        {"learns", true},
        {"debug", false},
        {"presentation", "bar"},
        {"sidebar", true},
        {"showsLevels", true},
        {"showsModel", true},
        // Whoever looks along at the screen needn't read that.
        {"showsRequest", false},
        {"showsNext", true},
        {"introduced", false},
    };
    return values;
}

// The settings that are one of a few, and what they can be.
const QHash<QString, QStringList> &choices() {
    static const QHash<QString, QStringList> known{{"view", {"screen", "window"}}, {"confirm", {"risky", "always"}},
                                                   {"speed", {"calm", "balanced", "fast"}}, {"cookies", {"", "accept", "refuse", "ask"}},
                                                   {"decides", {"", "gemini", "jev", "local"}}, {"talking", {"always", "held"}}, {"hearing", {"ai", "here"}},
                                                   {"voice", CodexVoice::voices() << "here"}, {"presentation", {"bar", "compact", "off"}}};
    return known;
}

} // namespace

QString Settings::configDirectory() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/omargo";
}

Settings::Settings(const QString &file, QObject *parent)
    : QObject(parent), m_file(file.isEmpty() ? configDirectory() + "/settings.json" : file) {
    QFile stored(m_file);
    const bool there = stored.exists(), opened = stored.open(QIODevice::ReadOnly);
    const QByteArray text = opened ? stored.readAll() : QByteArray();
    const QJsonDocument read = QJsonDocument::fromJson(text);
    m_values = read.object();
    // One comma too many, or a file that nobody may read, and the next change would
    // write over all of it.
    if (there && (!opened || (!read.isObject() && !text.trimmed().isEmpty()))) {
        stored.close();
        // An earlier one may hold what this one doesn't.
        m_setAside = m_file + ".broken";
        for (int number = 2; QFileInfo::exists(m_setAside) || QFileInfo(m_setAside).isSymLink(); ++number)
            m_setAside = m_file + ".broken-" + QString::number(number);
        if (!QFile::rename(m_file, m_setAside))
            m_setAside = m_file;
    }
    // A slider or a text field changes many times a second.
    m_saving.setSingleShot(true);
    m_saving.setInterval(250);
    connect(&m_saving, &QTimer::timeout, this, &Settings::save);
}

Settings::~Settings() {
    if (m_saving.isActive())
        save();
}

QJsonValue Settings::value(const QString &key) const {
    const QJsonValue fallback = defaults().value(key), stored = m_values.value(key);
    // A hand-edited file with the wrong kind of value, or one that doesn't
    // exist, counts as unset.
    const bool known = !choices().contains(key) || choices().value(key).contains(stored.toString());
    return known && stored.type() == fallback.type() ? stored : fallback;
}

void Settings::set(const QString &key, const QJsonValue &next) {
    if (value(key) == next)
        return;
    m_values[key] = next;
    m_saving.start();
    emit changed();
}

QStringList Settings::privateApps() const {
    QStringList apps;
    for (const QJsonValue &app : value("privateApps").toArray())
        apps << app.toString();
    return apps;
}

void Settings::setPrivateApps(const QStringList &apps) { set("privateApps", QJsonArray::fromStringList(apps)); }

QString Settings::providerOption(const QString &provider, const QString &option) const {
    return m_values.value("providers").toObject().value(provider).toObject().value(option).toString();
}

void Settings::setProviderOption(const QString &provider, const QString &option, const QString &next) {
    if (providerOption(provider, option) == next)
        return;
    QJsonObject providers = m_values.value("providers").toObject(), chosen = providers.value(provider).toObject();
    chosen[option] = next;
    providers[provider] = chosen;
    m_values["providers"] = providers;
    m_saving.start();
    emit changed();
}

QJsonObject Settings::modelOption(const QString &provider, const QString &endpoint, const QString &model, const QString &option) const {
    return m_values.value("providers").toObject().value(provider).toObject().value("models").toObject().value(endpoint).toObject()
        .value(model).toObject().value(option).toObject();
}

void Settings::setModelOption(const QString &provider, const QString &endpoint, const QString &model, const QString &option, const QJsonObject &next) {
    setModelOptions(provider, endpoint, model, {{option, next}});
}

void Settings::setModelOptions(const QString &provider, const QString &endpoint, const QString &model, const QJsonObject &next) {
    // Each lies within the one before it, and an empty one isn't kept.
    const QStringList way{"providers", provider, "models", endpoint, model};
    const auto put = [](QJsonObject *outer, const QString &name, const QJsonObject &inner) {
        if (inner.isEmpty())
            outer->remove(name);
        else
            outer->insert(name, inner);
    };
    std::function<QJsonObject(QJsonObject, qsizetype)> with = [&](QJsonObject outer, qsizetype depth) {
        if (depth < way.size())
            put(&outer, way[depth], with(outer.value(way[depth]).toObject(), depth + 1));
        else
            for (auto option = next.begin(); option != next.end(); ++option)
                put(&outer, option.key(), option->toObject());
        return outer;
    };
    const QJsonObject values = with(m_values, 0);
    if (values == m_values)
        return;
    m_values = values;
    m_saving.start();
    emit changed();
}

void Settings::dropModelOption(const QString &provider, const QString &option) {
    const QJsonObject places = m_values.value("providers").toObject().value(provider).toObject().value("models").toObject();
    for (auto place = places.begin(); place != places.end(); ++place)
        for (const QString &model : place.value().toObject().keys())
            setModelOption(provider, place.key(), model, option, {});
}

bool Settings::consented(const QString &provider) const { return providerOption(provider, "consent") == "yes"; }

void Settings::setConsented(const QString &provider, bool consented) {
    setProviderOption(provider, "consent", consented ? "yes" : "");
}

void Settings::save() {
    m_saving.stop();
    if (m_setAside == m_file) {
        emit saveFailed(tr("There is a mistake in %1, and it couldn't be set aside. Mend it or move it away, and start Omargo again.").arg(m_file));
        return;
    }
    // The user's own words are in it, so it is nobody else's to read.
    QDir().mkpath(QFileInfo(m_file).absolutePath(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    QSaveFile file(m_file);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly) || !file.setPermissions(QFile::ReadOwner | QFile::WriteOwner)
        || file.write(QJsonDocument(m_values).toJson()) < 0 || !file.commit()) {
        m_failed = true;
        emit saveFailed(file.errorString());
    } else if (std::exchange(m_failed, false)) {
        emit saveFailed({});
    }
}
