#pragma once

#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>

#include <functional>

#include "jsonrequests.h"

class BrowserLogin;
class Secrets;
class Settings;

// Sign in with ChatGPT for apps on the user's own PC, so that their plan pays
// for what Omargo asks: https://developers.openai.com/siwc/token-sharing-open-source
//
// The first sign-in registers Omargo for this user, and OpenAI gives out a
// client ID for it that later ones use again. The renewable token and the
// address it belongs to are in the keyring; the token that opens the door
// lasts an hour and is only ever in memory.
class ChatGptLogin : public QObject {
    Q_OBJECT

public:
    struct Places {
        QUrl authorize{"https://auth.openai.com/api/accounts/authorize"};
        QUrl token{"https://auth.openai.com/api/accounts/oauth/token"};
        QUrl revoke{"https://auth.openai.com/api/accounts/oauth/revoke"};
        QString issuer = "https://auth.openai.com";
        QString resource = "https://api.openai.com/v1";
        std::function<bool(const QUrl &url)> open;
    };
    ChatGptLogin(Settings *settings, Secrets *secrets, const Places &places, QObject *parent = nullptr);

    bool signedIn() const;
    // The e-mail address of the account, once the keyring has been read.
    QString account() const { return m_session.email; }
    // The keyring has been read, so asking for a token won't make it ask the user.
    bool loaded() const { return !m_session.refresh.isEmpty(); }
    // Another number after each sign-in and sign-out.
    int session() const { return m_sessionNumber; }
    // Something the user should know about the last sign-out.
    QString note() const { return m_note; }

    // While signed in, it asks for an account anew, so the user can switch.
    void signIn();
    void cancel();
    void signOut();

    // A token that is good for a while yet, renewed first when it isn't. However
    // many ask at once, it is renewed only once: the old one is void after that.
    void token(const std::function<void(const QString &token, const QString &error)> &done);
    // OpenAI doesn't take this one, although it should still be good.
    void refused(const QString &token);

signals:
    // Signed in or out, or the account became known.
    void changed();
    void finished(bool ok, const QString &message);

private:
    struct Session {
        QString client;
        QString email;
        QString refresh;
    };
    // What came back from a sign-in.
    struct Arrival {
        Session session;
        QString account;
        QString access;
        qint64 until = 0;
        QString problem;
        bool planRefused = false;
    };
    static QString record(const Session &session);
    static Session parsed(const QString &record);
    void exchange(const QString &client, bool known, const QString &code);
    Arrival check(const JsonAnswer &answer, const QString &client, bool known) const;
    void keep(const Arrival &arrival);
    void end(bool ok, const QString &message, bool planRefused = false);
    void load();
    void renew();
    void renewed(const JsonAnswer &answer);
    void tellWaiting(const QString &token, const QString &error);
    void forget();
    void revoke(const Session &session, int triesLeft);

    Settings *m_settings;
    QPointer<Secrets> m_secrets;
    Places m_places;
    JsonRequests m_requests;

    Session m_session;
    int m_sessionNumber = 0;
    QString m_access;
    qint64 m_accessUntil = 0; // In seconds since 1970: a clock that goes on while the PC sleeps.
    bool m_busy = false;
    QList<std::function<void(const QString &, const QString &)>> m_waiting;

    BrowserLogin *m_browser = nullptr;
    QString m_nonce;
    int m_attempt = 0;
    // The last sign-in came back without permission to use the plan, or with
    // the client of another account: ask again from the start.
    bool m_askConsent = false;
    bool m_startOver = false;
    QString m_note;
};
