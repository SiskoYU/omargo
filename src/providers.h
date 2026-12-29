#pragma once

#include <QObject>
#include <QVariantList>

#include "engine.h"
#include "providerplaces.h"
#include "secrets.h"
#include "settings.h"

// Every AI the user can put behind Omargo, what each still needs, and the
// engine for the one in use.
//
// Each is a map for QML:
//   id           "ollama", "llamacpp", "lmstudio", "omarchy", "custom", "chatgpt",
//                "codex", "openai", "anthropic", "gemini", "mistral", "openrouter"
//   name         "Ollama"
//   kind         "local", "subscription" or "key"
//   about        one line on what it is
//   privacy      where the screen goes, in one plain sentence
//   leavesPc     true when pictures of the screen go to any other machine
//   state        "checking", "ready", "missing" (not installed or not running),
//                "signin", "key", "model" (none that can see and use tools)
//   status       that state in words
//   proof        what is really known about the chosen model, as "ready" also stands
//                for a key that nobody tried: empty when there is nothing to say,
//                "saved" (a key or an address, and nobody asked yet), "found" (it
//                answered, and has the model), "limited" (too many requests, or the
//                plan is used up), "unsure" (it couldn't be found out), or "tested" or
//                "failed" (what came of test(), asked exactly as it is now)
//   testedOn     the day it did, as 2026-12-28, or nothing; also when it is "limited" or
//                "unsure" at the moment
//   failedOn     the day it didn't, with "failed" only
//   preview      true when Omargo was never tried with a real account or a real
//                installation of it
//   address      for a local server or a custom one; editable when addressable
//   addressable
//   model        the chosen model's id; models  [{id, name, fits, note}]
//   byName       this server doesn't list its models: the user types the name of one
//   link         a page on how to get it or manage it
//   command      what to run in a terminal to get further, when there is one
//   account      who is signed in, when that is known
//   hears        the chosen model understands speech by itself
//   canBeFast    the chosen model has a fast mode with this plan
//   fast         the user turned that on
//   tuning       how the chosen model on a local server is asked to work, or nothing
//                for the others: compact, normalized, usual (as always), suggested (as
//                preset() makes it), measured (that comes from measurements with this
//                very model), and tried, how it did at pointing in a picture:
//                {hits, of, ok}. Ollama alone also has direct, canBeDirect, context and
//                steady.
//   comparison   for a local server, the last one of the chosen model as it is asked to
//                work now: running, scores as in compared() below, and message, why
//                it stopped too soon. Without one it is false, empty and empty.
//
// A model that doesn't fit is the user's own choice, gone missing for now.
//
// A locked keyring asks the user for a password, so a key is read only for the
// provider in use, and for one the settings show: refreshOne(), or test(). The
// others say "ready" because a key was saved, without anybody being asked.
class Providers : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList list READ list NOTIFY changed)
    // The one in use, or an empty map.
    Q_PROPERTY(QVariantMap current READ current NOTIFY changed)
    // Whether the one that is at work gets the sound of what is said, when Settings
    // has that. While a task runs that may be another than the chosen one.
    Q_PROPERTY(bool hearsNow READ hears NOTIFY changed)

public:
    Providers(Settings *settings, Secrets *secrets, QObject *parent = nullptr);
    Providers(Settings *settings, Secrets *secrets, const ProviderPlaces &places, QObject *parent = nullptr);
    ~Providers() override;

    QVariantList list() const;
    QVariantMap current() const { return find(m_settings->provider()); }
    Q_INVOKABLE QVariantMap find(const QString &id) const;

    // Looks again at what is installed, running and signed in.
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void refreshOne(const QString &id);
    Q_INVOKABLE void choose(const QString &id);
    Q_INVOKABLE void setModel(const QString &id, const QString &model);
    // Sooner an answer, for 2 to 2.5 times as much of the plan.
    Q_INVOKABLE void setFast(const QString &id, bool fast);
    // For the chosen model on a local server: "compact" or "normalized" on or off, and in
    // Ollama also "direct" or "steady", or how many tokens of "context". A task that is
    // going on ends as it began.
    Q_INVOKABLE void tune(const QString &id, const QString &option, const QVariant &value);
    // What measured best on a small graphics card, and as it always was.
    Q_INVOKABLE void preset(const QString &id);
    Q_INVOKABLE void resetTuning(const QString &id);
    Q_INVOKABLE void setAddress(const QString &id, const QString &address);
    Q_INVOKABLE void setKey(const QString &id, const QString &key);
    Q_INVOKABLE void removeKey(const QString &id);
    // Opens the browser; the answer comes back to a port on this PC.
    Q_INVOKABLE void signIn(const QString &id);
    Q_INVOKABLE void cancelSignIn();
    Q_INVOKABLE void signOut(const QString &id);
    // Has the model look at a small made-up picture and press its button, so
    // the user finds out here, not halfway a task, that it can't.
    Q_INVOKABLE void test(const QString &id);
    // Several made-up tasks, as the model is asked to work now and in the other
    // way: as always, or as preset() has it. Remembers how well it points.
    Q_INVOKABLE void compare(const QString &id);
    Q_INVOKABLE void cancelComparing(const QString &id);

    // The engine for the provider in use, made new when the choice, address or key
    // changed. With another model, or fast mode, the same engine goes on with the
    // conversation from the next request on. Null, with why, when it isn't ready.
    virtual Engine *engine(QString *why = nullptr);
    // Not known yet whether it is there, as in the first moments after the start.
    // Looking that up takes a few seconds at times.
    virtual bool isLooking() const;
    virtual void whenKnown(const std::function<void()> &then);
    // One of its own for this provider, set to work the same way, for whoever asks.
    // The conversation that is going on isn't disturbed.
    Engine *engineApart(const QString &id, QString *why = nullptr);
    // The model that is at work, or comes next, understands speech by itself.
    virtual bool hears() const;

signals:
    void changed();
    // The engine in use is no longer the right one; ask for it again.
    void engineChanged();
    void signInFinished(const QString &id, bool ok, const QString &message);
    void tested(const QString &id, bool ok, const QString &message);
    // How far a comparison is. Each of the scores is a map: name ("now", "usual"
    // or "suggested"), pointed out of points, chosen out of choices, missed,
    // timedOut, seconds (the median) and onCard (percent, or -1). Over says there
    // is nothing more to come, and message why when that is too soon.
    void compared(const QString &id, const QVariantList &scores, bool over, const QString &message);

private:
    struct Private;
    Private *d = nullptr;
    Settings *m_settings;
    Secrets *m_secrets;
};
