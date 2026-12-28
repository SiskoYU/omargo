#pragma once

#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <QTimer>

// What the user chose, in ~/.config/omargo/settings.json. Secrets are never
// here: they are in the keyring (see Secrets).
class Settings : public QObject {
    Q_OBJECT
    // Which entry of Providers is in use, and the model picked for each.
    Q_PROPERTY(QString provider READ provider WRITE setProvider NOTIFY changed)
    Q_PROPERTY(QString shortcut READ shortcut WRITE setShortcut NOTIFY changed)
    // "screen": the monitor in use; "window": only the window in front.
    Q_PROPERTY(QString view READ view WRITE setView NOTIFY changed)
    // "risky": ask before what can't be undone; "always": ask before every step.
    Q_PROPERTY(QString confirm READ confirm WRITE setConfirm NOTIFY changed)
    // "calm", "balanced" or "fast": how quickly the pointer travels.
    Q_PROPERTY(QString speed READ speed WRITE setSpeed NOTIFY changed)
    Q_PROPERTY(QString instructions READ instructions WRITE setInstructions NOTIFY changed)
    // Window classes that are never captured, read or acted on.
    Q_PROPERTY(QStringList privateApps READ privateApps WRITE setPrivateApps NOTIFY changed)
    // What to do when a website asks about cookies: "accept", "refuse", "ask" each
    // time, or empty as long as the user hasn't said.
    Q_PROPERTY(QString cookies READ cookies WRITE setCookies NOTIFY changed)
    // The language the user speaks, such as "nl"; empty for what Voxtype is set to.
    Q_PROPERTY(QString speechLanguage READ speechLanguage WRITE setSpeechLanguage NOTIFY changed)
    // "always": a tap on the shortcut, and Omargo listens until the next one;
    // "held": only while the shortcut is held down, and a tap is for typing.
    Q_PROPERTY(QString talking READ talking WRITE setTalking NOTIFY changed)
    // "ai": an AI that hears gets the sound of what is said; "here": it only gets
    // the text that is made of it on this PC.
    Q_PROPERTY(QString hearing READ hearing WRITE setHearing NOTIFY changed)
    // Whoever talks gets the answer aloud, if there is a voice for that.
    Q_PROPERTY(bool speaks READ speaks WRITE setSpeaks NOTIFY changed)
    Q_PROPERTY(bool startAtLogin READ startAtLogin WRITE setStartAtLogin NOTIFY changed)
    Q_PROPERTY(bool keepLog READ keepLog WRITE setKeepLog NOTIFY changed)
    Q_PROPERTY(bool learns READ learns WRITE setLearns NOTIFY changed)
    // Where the old file is, when there was a mistake in it and it couldn't be read.
    Q_PROPERTY(QString setAside READ setAside CONSTANT)

public:
    explicit Settings(const QString &file = {}, QObject *parent = nullptr);
    ~Settings() override;

    QString provider() const { return text("provider"); }
    void setProvider(const QString &value) { set("provider", value); }
    QString shortcut() const { return text("shortcut"); }
    void setShortcut(const QString &value) { set("shortcut", value); }
    QString view() const { return text("view"); }
    void setView(const QString &value) { set("view", value); }
    QString confirm() const { return text("confirm"); }
    void setConfirm(const QString &value) { set("confirm", value); }
    QString speed() const { return text("speed"); }
    void setSpeed(const QString &value) { set("speed", value); }
    QString instructions() const { return text("instructions"); }
    void setInstructions(const QString &value) { set("instructions", value); }
    QStringList privateApps() const;
    void setPrivateApps(const QStringList &value);
    QString cookies() const { return text("cookies"); }
    void setCookies(const QString &value) { set("cookies", value); }
    QString speechLanguage() const { return text("speechLanguage"); }
    void setSpeechLanguage(const QString &value) { set("speechLanguage", value); }
    QString talking() const { return text("talking"); }
    void setTalking(const QString &value) { set("talking", value); }
    QString hearing() const { return text("hearing"); }
    void setHearing(const QString &value) { set("hearing", value); }
    bool speaks() const { return value("speaks").toBool(); }
    void setSpeaks(bool value) { set("speaks", value); }
    bool startAtLogin() const { return value("startAtLogin").toBool(); }
    void setStartAtLogin(bool value) { set("startAtLogin", value); }
    bool keepLog() const { return value("keepLog").toBool(); }
    void setKeepLog(bool value) { set("keepLog", value); }
    bool learns() const { return value("learns").toBool(); }
    void setLearns(bool value) { set("learns", value); }
    QString setAside() const { return m_setAside; }

    // Per provider: "model", "address" (of a server), and whatever else it needs.
    Q_INVOKABLE QString providerOption(const QString &provider, const QString &option) const;
    Q_INVOKABLE void setProviderOption(const QString &provider, const QString &option, const QString &value);
    // The user has read where this provider's data goes, and agreed. Nothing is
    // captured or sent before that.
    Q_INVOKABLE bool consented(const QString &provider) const;
    Q_INVOKABLE void setConsented(const QString &provider, bool consented);

    // Writes what is still waiting to be written.
    void save();
    static QString configDirectory();

signals:
    void changed();
    void saveFailed(const QString &message);

private:
    QJsonValue value(const QString &key) const;
    QString text(const QString &key) const { return value(key).toString(); }
    void set(const QString &key, const QJsonValue &value);

    QString m_file, m_setAside;
    QJsonObject m_values;
    QTimer m_saving;
};
