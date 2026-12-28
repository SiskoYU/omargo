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

    // The engine for the provider in use, made new when the choice, model,
    // address or key changed. Null, with why, when it isn't ready.
    virtual Engine *engine(QString *why = nullptr);
    // The model in use understands speech by itself.
    virtual bool hears() const { return current().value("hears").toBool(); }

signals:
    void changed();
    // The engine in use is no longer the right one; ask for it again.
    void engineChanged();
    void signInFinished(const QString &id, bool ok, const QString &message);
    void tested(const QString &id, bool ok, const QString &message);

private:
    struct Private;
    Private *d = nullptr;
    Settings *m_settings;
    Secrets *m_secrets;
};
