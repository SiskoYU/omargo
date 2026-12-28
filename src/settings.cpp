#include "settings.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>

namespace {

const QJsonObject &defaults() {
    static const QJsonObject values{
        {"provider", ""},
        {"shortcut", "SUPER + ALT + O"},
        {"view", "screen"},
        {"confirm", "risky"},
        {"speed", "balanced"},
        {"instructions", ""},
        // Password managers and key tools. Whatever is in them is nobody's
        // business, least of all a model's.
        {"privateApps", QJsonArray{"1password", "com.onepassword.OnePassword", "org.keepassxc.KeePassXC", "Bitwarden",
                                   "com.bitwarden.desktop", "org.gnome.seahorse.Application", "Proton Pass", "Enpass",
                                   "dashlane", "pinentry-qt", "gcr-prompter", "polkit-gnome-authentication-agent-1"}},
        {"cookies", ""},
        {"speechLanguage", ""},
        {"talking", "always"},
        {"hearing", "ai"},
        {"speaks", true},
        {"startAtLogin", false},
        {"keepLog", true},
        {"learns", true},
    };
    return values;
}

// The settings that are one of a few, and what they can be.
const QHash<QString, QStringList> &choices() {
    static const QHash<QString, QStringList> known{{"view", {"screen", "window"}}, {"confirm", {"risky", "always"}},
                                                   {"speed", {"calm", "balanced", "fast"}}, {"cookies", {"", "accept", "refuse", "ask"}},
                                                   {"talking", {"always", "held"}}, {"hearing", {"ai", "here"}}};
    return known;
}

} // namespace

QString Settings::configDirectory() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/omargo";
}

Settings::Settings(const QString &file, QObject *parent)
    : QObject(parent), m_file(file.isEmpty() ? configDirectory() + "/settings.json" : file) {
    QFile stored(m_file);
    if (stored.open(QIODevice::ReadOnly)) {
        const QByteArray text = stored.readAll();
        const QJsonDocument read = QJsonDocument::fromJson(text);
        m_values = read.object();
        // One comma too many, and the next change would write over all of it.
        if (!read.isObject() && !text.trimmed().isEmpty()) {
            m_setAside = m_file + ".broken";
            QFile::remove(m_setAside);
            stored.close();
            QFile::rename(m_file, m_setAside);
        }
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

bool Settings::consented(const QString &provider) const { return providerOption(provider, "consent") == "yes"; }

void Settings::setConsented(const QString &provider, bool consented) {
    setProviderOption(provider, "consent", consented ? "yes" : "");
}

void Settings::save() {
    m_saving.stop();
    // The user's own words are in it, so it is nobody else's to read.
    QDir().mkpath(QFileInfo(m_file).absolutePath(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    QSaveFile file(m_file);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly) || !file.setPermissions(QFile::ReadOwner | QFile::WriteOwner)
        || file.write(QJsonDocument(m_values).toJson()) < 0 || !file.commit())
        emit saveFailed(file.errorString());
}
