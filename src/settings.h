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
    // Whether to ask before one window is closed. A terminal and all windows at once are
    // asked about in any case. What isn't saved is up to the app, and not every one asks.
    Q_PROPERTY(bool asksToClose READ asksToClose WRITE setAsksToClose NOTIFY changed)
    // Whether it looks once more at what it made, after the answer, and puts right what
    // isn't. That takes one more question to the AI.
    Q_PROPERTY(bool checks READ checks WRITE setChecks NOTIFY changed)
    // Whether the AI may begin with the first part of a request while the user still talks.
    Q_PROPERTY(bool startsEarly READ startsEarly WRITE setStartsEarly NOTIFY changed)
    Q_PROPERTY(QString instructions READ instructions WRITE setInstructions NOTIFY changed)
    // Window classes that are never captured, read or acted on.
    Q_PROPERTY(QStringList privateApps READ privateApps WRITE setPrivateApps NOTIFY changed)
    // What to do when a website asks about cookies: "accept", "refuse", "ask" each
    // time, or empty as long as the user hasn't said.
    Q_PROPERTY(QString cookies READ cookies WRITE setCookies NOTIFY changed)
    // What turns speech into text, see Voice::models(); empty for what Voxtype is set to.
    Q_PROPERTY(QString speechModel READ speechModel WRITE setSpeechModel NOTIFY changed)
    // The language the user speaks, such as "nl"; empty for what Voxtype is set to.
    Q_PROPERTY(QString speechLanguage READ speechLanguage WRITE setSpeechLanguage NOTIFY changed)
    // The small model that is asked whether something is one plain thing to do, before the
    // AI is: "gemini", "jev", or empty for none. See Decider.
    Q_PROPERTY(QString decides READ decides WRITE setDecides NOTIFY changed)
    Q_PROPERTY(bool glances READ glances WRITE setGlances NOTIFY changed)
    // "always": a tap on the shortcut, and Omargo listens until the next one;
    // "held": only while the shortcut is held down, and a tap is for typing.
    Q_PROPERTY(QString talking READ talking WRITE setTalking NOTIFY changed)
    // "ai": an AI that hears gets the sound of what is said; "here": it only gets
    // the text that is made of it on this PC.
    Q_PROPERTY(QString hearing READ hearing WRITE setHearing NOTIFY changed)
    // Whoever talks gets the answer aloud, if there is a voice for that and more in
    // it than that it is done.
    Q_PROPERTY(bool speaks READ speaks WRITE setSpeaks NOTIFY changed)
    // Which voice that is: one of ChatGPT's when the AI is Codex, or "here" for
    // one on this PC. Any other AI has the last.
    Q_PROPERTY(QString voice READ voice WRITE setVoice NOTIFY changed)
    Q_PROPERTY(bool startAtLogin READ startAtLogin WRITE setStartAtLogin NOTIFY changed)
    Q_PROPERTY(bool keepLog READ keepLog WRITE setKeepLog NOTIFY changed)
    // A log of everything, to find out what went wrong. See DebugLog.
    Q_PROPERTY(bool debug READ debug WRITE setDebug NOTIFY changed)
    Q_PROPERTY(bool learns READ learns WRITE setLearns NOTIFY changed)
    // Where Omargo shows itself: "bar" is a strip over the full width under the
    // desktop's own bar, which the windows make room for; "compact" is the small
    // panel that lies over them; "off" is that panel, and only for what the user
    // opens or has to answer. See Assistant::docked.
    Q_PROPERTY(QString presentation READ presentation WRITE setPresentation NOTIFY changed)
    // Whether the window with a task's steps can be opened.
    Q_PROPERTY(bool sidebar READ sidebar WRITE setSidebar NOTIFY changed)
    // What the strip and that window show besides what is being done: how loud the
    // microphone is, the name of the model, what was asked, and what comes next.
    Q_PROPERTY(bool showsLevels READ showsLevels WRITE setShowsLevels NOTIFY changed)
    Q_PROPERTY(bool showsModel READ showsModel WRITE setShowsModel NOTIFY changed)
    Q_PROPERTY(bool showsRequest READ showsRequest WRITE setShowsRequest NOTIFY changed)
    Q_PROPERTY(bool showsNext READ showsNext WRITE setShowsNext NOTIFY changed)
    // Whether the introduction has been shown.
    Q_PROPERTY(bool introduced READ introduced WRITE setIntroduced NOTIFY changed)
    // Where the old file is, when there was a mistake in it and it couldn't be read.
    // It may be where it was: then nothing is saved, or that would be the end of it.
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
    bool asksToClose() const { return value("asksToClose").toBool(); }
    void setAsksToClose(bool value) { set("asksToClose", value); }
    bool checks() const { return value("checks").toBool(); }
    void setChecks(bool value) { set("checks", value); }
    bool startsEarly() const { return value("startsEarly").toBool(); }
    void setStartsEarly(bool value) { set("startsEarly", value); }
    QString instructions() const { return text("instructions"); }
    void setInstructions(const QString &value) { set("instructions", value); }
    QStringList privateApps() const;
    void setPrivateApps(const QStringList &value);
    QString cookies() const { return text("cookies"); }
    void setCookies(const QString &value) { set("cookies", value); }
    QString speechModel() const { return text("speechModel"); }
    void setSpeechModel(const QString &value) { set("speechModel", value); }
    QString speechLanguage() const { return text("speechLanguage"); }
    void setSpeechLanguage(const QString &value) { set("speechLanguage", value); }
    QString decides() const { return text("decides"); }
    void setDecides(const QString &value) { set("decides", value); }
    // Whether that one also gets to see the screen.
    bool glances() const { return value("glances").toBool(); }
    void setGlances(bool value) { set("glances", value); }
    QString talking() const { return text("talking"); }
    void setTalking(const QString &value) { set("talking", value); }
    QString hearing() const { return text("hearing"); }
    void setHearing(const QString &value) { set("hearing", value); }
    bool speaks() const { return value("speaks").toBool(); }
    void setSpeaks(bool value) { set("speaks", value); }
    QString voice() const { return text("voice"); }
    void setVoice(const QString &value) { set("voice", value); }
    bool startAtLogin() const { return value("startAtLogin").toBool(); }
    void setStartAtLogin(bool value) { set("startAtLogin", value); }
    bool keepLog() const { return value("keepLog").toBool(); }
    void setKeepLog(bool value) { set("keepLog", value); }
    bool debug() const { return value("debug").toBool(); }
    void setDebug(bool value) { set("debug", value); }
    bool learns() const { return value("learns").toBool(); }
    void setLearns(bool value) { set("learns", value); }
    QString presentation() const { return text("presentation"); }
    void setPresentation(const QString &value) { set("presentation", value); }
    bool sidebar() const { return value("sidebar").toBool(); }
    void setSidebar(bool value) { set("sidebar", value); }
    bool showsLevels() const { return value("showsLevels").toBool(); }
    void setShowsLevels(bool value) { set("showsLevels", value); }
    bool showsModel() const { return value("showsModel").toBool(); }
    void setShowsModel(bool value) { set("showsModel", value); }
    bool showsRequest() const { return value("showsRequest").toBool(); }
    void setShowsRequest(bool value) { set("showsRequest", value); }
    bool showsNext() const { return value("showsNext").toBool(); }
    void setShowsNext(bool value) { set("showsNext", value); }
    bool introduced() const { return value("introduced").toBool(); }
    void setIntroduced(bool value) { set("introduced", value); }
    QString setAside() const { return m_setAside; }

    // Per provider: "model", "address" (of a server), and whatever else it needs.
    Q_INVOKABLE QString providerOption(const QString &provider, const QString &option) const;
    Q_INVOKABLE void setProviderOption(const QString &provider, const QString &option, const QString &value);
    // How one model on one server is asked to work, and how well it did when that
    // was tried out: see LocalProfile. Nothing kept means nothing was said about it.
    QJsonObject modelOption(const QString &provider, const QString &endpoint, const QString &model, const QString &option) const;
    void setModelOption(const QString &provider, const QString &endpoint, const QString &model, const QString &option, const QJsonObject &value);
    // Several of them, by name, as one change. An empty one goes.
    void setModelOptions(const QString &provider, const QString &endpoint, const QString &model, const QJsonObject &values);
    // For every model of this provider, wherever it is.
    void dropModelOption(const QString &provider, const QString &option);
    // The user has read where this provider's data goes, and agreed. Nothing is
    // captured or sent before that.
    Q_INVOKABLE bool consented(const QString &provider) const;
    Q_INVOKABLE void setConsented(const QString &provider, bool consented);

    // Writes what is still waiting to be written.
    void save();
    static QString configDirectory();

signals:
    void changed();
    // Without a message once it did work again after a time that it didn't.
    void saveFailed(const QString &message);

private:
    QJsonValue value(const QString &key) const;
    QString text(const QString &key) const { return value(key).toString(); }
    void set(const QString &key, const QJsonValue &value);

    QString m_file, m_setAside;
    QJsonObject m_values;
    QTimer m_saving;
    bool m_failed = false;
};
