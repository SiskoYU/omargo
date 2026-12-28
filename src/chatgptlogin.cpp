#include "chatgptlogin.h"

#include <QDateTime>
#include <QDesktopServices>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTimer>
#include <QUuid>

#include "browserlogin.h"
#include "secrets.h"
#include "settings.h"

namespace {

const char *const kProvider = "chatgpt";
const char *const kNewClient = "dynamic_agent_client";
const char *const kUsePlan = "chatgpt.tokens.use.direct";
const char *const kScopes = "openid profile email offline_access resource.invoke chatgpt.tokens.use.direct";
const int kTimeout = 20000;
// Renewed this long before it runs out, so a long answer doesn't outlast it.
const int kMargin = 120;
// This PC's clock may be off by a little; the nonce already proves the answer is new.
const int kClockError = 300;

qint64 now() { return QDateTime::currentSecsSinceEpoch(); }

// {"error": "invalid_grant"} or {"error": {"code": "invalid_grant"}}.
QString errorCode(const QJsonObject &body) {
    const QJsonValue error = body.value("error");
    return error.isObject() ? error.toObject().value("code").toString() : error.toString();
}

// These say the renewable token will never work again. Anything else may pass.
bool isOver(const QString &code) {
    static const QStringList codes{"invalid_grant", "invalid_refresh_token", "token_expired", "refresh_token_expired",
                                   "refresh_token_invalidated", "refresh_token_reused", "invalid_client"};
    return codes.contains(code);
}

bool mayUsePlan(const QJsonObject &body) {
    return body.value("scope").toString().split(' ').contains(kUsePlan);
}

} // namespace

QString ChatGptLogin::record(const Session &session) {
    return QJsonDocument(QJsonObject{{"client", session.client}, {"email", session.email}, {"refresh", session.refresh}})
        .toJson(QJsonDocument::Compact);
}

ChatGptLogin::Session ChatGptLogin::parsed(const QString &record) {
    const QJsonObject object = QJsonDocument::fromJson(record.toUtf8()).object();
    return {object.value("client").toString(), object.value("email").toString(), object.value("refresh").toString()};
}

ChatGptLogin::ChatGptLogin(Settings *settings, Secrets *secrets, const Places &places, QObject *parent)
    : QObject(parent), m_settings(settings), m_secrets(secrets), m_places(places) {
    if (!m_places.open)
        m_places.open = [](const QUrl &url) { return QDesktopServices::openUrl(url); };
}

// Kept in the settings, so that knowing it never makes the keyring ask for its password.
bool ChatGptLogin::signedIn() const { return m_settings->providerOption(kProvider, "signedIn") == "yes"; }

void ChatGptLogin::signIn() {
    cancel();
    const int attempt = ++m_attempt;
    m_browser = new BrowserLogin("/auth/callback", this);
    if (!m_browser->listen()) {
        end(false, tr("Omargo couldn't open a port on this PC for your browser to come back to."));
        return;
    }

    // Says which PC this is without saying anything about it.
    QString host = m_settings->providerOption(kProvider, "host");
    if (host.isEmpty()) {
        host = "urn:uuid:" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        m_settings->setProviderOption(kProvider, "host", host);
    }

    // A client ID belongs to one account, so another account needs another.
    const QString saved = signedIn() || m_startOver ? QString() : m_settings->providerOption(kProvider, "client");
    const bool known = !saved.isEmpty();
    m_nonce = BrowserLogin::random();
    JsonRequests::Fields fields{{"response_type", "code"},
                                {"client_id", known ? saved : kNewClient},
                                {"ext_agent_host_id", host},
                                {"redirect_uri", QString("http://127.0.0.1:%1/auth/callback").arg(m_browser->port())},
                                {"scope", kScopes},
                                {"resource", m_places.resource},
                                {"state", m_browser->state()},
                                {"nonce", m_nonce},
                                {"code_challenge", m_browser->challenge()},
                                {"code_challenge_method", "S256"}};
    if (!known)
        fields << qMakePair(QString("agent_name_hint"), QString("Omargo"));
    if (m_askConsent)
        fields << qMakePair(QString("prompt"), QString("consent"));

    connect(m_browser, &BrowserLogin::failed, this, [this](const QString &message) { end(false, message); });
    connect(m_browser, &BrowserLogin::answered, this, [this, attempt, saved, known](const QUrlQuery &answer) {
        if (attempt != m_attempt)
            return;
        const QString error = answer.queryItemValue("error", QUrl::FullyDecoded);
        const QString code = answer.queryItemValue("code", QUrl::FullyDecoded);
        const QString issued = answer.queryItemValue("client_id", QUrl::FullyDecoded);
        if (error == "access_denied")
            end(false, tr("You didn't allow it, so nothing was changed."));
        else if (!error.isEmpty() || code.isEmpty())
            end(false, tr("OpenAI couldn't sign you in. Try again."));
        else if (known ? !issued.isEmpty() && issued != saved : issued.isEmpty())
            end(false, tr("OpenAI's answer wasn't complete, so you aren't signed in. Try again."));
        else
            exchange(known ? saved : issued, known, code);
    });

    QUrl url = m_places.authorize;
    url.setQuery(QString::fromLatin1(JsonRequests::encoded(fields)), QUrl::StrictMode);
    if (!m_places.open(url))
        end(false, tr("Omargo couldn't open your browser."));
}

void ChatGptLogin::exchange(const QString &client, bool known, const QString &code) {
    const int attempt = m_attempt;
    m_requests.postForm(m_places.token,
                        {{"grant_type", "authorization_code"},
                         {"client_id", client},
                         {"code", code},
                         {"code_verifier", m_browser->verifier()},
                         {"redirect_uri", QString("http://127.0.0.1:%1/auth/callback").arg(m_browser->port())},
                         {"resource", m_places.resource}},
                        kTimeout, [this, attempt, client, known](const JsonAnswer &answer) {
        const Arrival arrival = check(answer, client, known);
        if (attempt == m_attempt && arrival.problem.isEmpty()) {
            keep(arrival);
            return;
        }
        // Cancelled meanwhile, or not good enough: don't leave it lying about.
        if (!arrival.session.refresh.isEmpty())
            revoke(arrival.session, 0);
        if (attempt != m_attempt)
            return;
        if (arrival.planRefused) {
            m_settings->setProviderOption(kProvider, "client", arrival.session.client);
            m_settings->setProviderOption(kProvider, "account", arrival.account);
        }
        end(false, arrival.problem, arrival.planRefused);
    });
}

// Reads what the sign-in gave, and says what is wrong with it, if anything.
//
// The ID token's signature isn't checked: it came straight from OpenAI over
// TLS, not through the browser, which OpenID Connect takes as proof enough
// (Core 1.0, 3.1.3.7, point 6).
ChatGptLogin::Arrival ChatGptLogin::check(const JsonAnswer &answer, const QString &client, bool known) const {
    Arrival arrival;
    if (answer.status == 0) {
        arrival.problem = tr("OpenAI can't be reached. Check your internet connection and try again.");
        return arrival;
    }
    arrival.access = answer.body.value("access_token").toString();
    arrival.until = now() + answer.body.value("expires_in").toInt(3600);
    arrival.session.client = client;
    arrival.session.refresh = answer.body.value("refresh_token").toString();
    if (!answer.ok() || arrival.session.refresh.isEmpty() || arrival.access.isEmpty()) {
        arrival.problem = tr("OpenAI couldn't sign you in. Try again.");
        return arrival;
    }

    const QByteArrayList parts = answer.body.value("id_token").toString().toLatin1().split('.');
    const QJsonObject claims = parts.size() == 3
        ? QJsonDocument::fromJson(QByteArray::fromBase64(parts[1], QByteArray::Base64UrlEncoding)).object() : QJsonObject();
    const QJsonValue audience = claims.value("aud");
    const bool several = audience.isArray() && audience.toArray().size() > 1;
    const bool forUs = (audience.isArray() ? audience.toArray().contains(client) : audience.toString() == client)
        && (claims.contains("azp") || several ? claims.value("azp").toString() == client : true);
    arrival.account = claims.value("sub").toString();
    arrival.session.email = claims.value("email").toString();
    if (!forUs || arrival.account.isEmpty() || claims.value("iss").toString() != m_places.issuer
        || claims.value("nonce").toString() != m_nonce || claims.value("exp").toDouble() < now() - kClockError
        || claims.value("iat").toDouble() > now() + kClockError) {
        arrival.problem = tr("OpenAI's answer wasn't complete, so you aren't signed in. Try again.");
    } else if (known && arrival.account != m_settings->providerOption(kProvider, "account")) {
        arrival.problem = tr("That is another ChatGPT account than before. Sign in once more to switch to it.");
    } else if (!mayUsePlan(answer.body)) {
        arrival.planRefused = true;
        arrival.problem = tr("You're signed in to ChatGPT, but Omargo may not use your plan. Sign in again and allow that.");
    }
    return arrival;
}

void ChatGptLogin::keep(const Arrival &arrival) {
    if (!m_secrets)
        return;
    // Too late to cancel now. What is still on its way for the account before
    // this one must not end up in the keyring over this.
    ++m_attempt;
    m_browser->disconnect(this);
    m_browser->deleteLater();
    m_browser = nullptr;
    const int session = ++m_sessionNumber;
    m_busy = true;
    m_secrets->set(kProvider, record(arrival.session),
                   [this, session, guard = QPointer<ChatGptLogin>(this), arrival](bool ok, const QString &error) {
        if (!guard)
            return;
        // Signed out while the keyring was still writing.
        if (session != m_sessionNumber) {
            revoke(arrival.session, 0);
            end(false, tr("The sign-in was cancelled."));
            return;
        }
        if (!ok) {
            revoke(arrival.session, 0);
            tellWaiting({}, error);
            end(false, error);
            return;
        }
        if (!m_session.refresh.isEmpty())
            revoke(m_session, 0);
        m_session = arrival.session;
        m_access = arrival.access;
        m_accessUntil = arrival.until;
        m_note.clear();
        m_settings->setProviderOption(kProvider, "client", m_session.client);
        m_settings->setProviderOption(kProvider, "account", arrival.account);
        m_settings->setProviderOption(kProvider, "signedIn", "yes");
        tellWaiting(m_access, {});
        emit changed();
        end(true, tr("You're signed in. Omargo now uses your ChatGPT plan."));
    });
}

void ChatGptLogin::end(bool ok, const QString &message, bool planRefused) {
    ++m_attempt;
    if (m_browser) {
        // The browser can come back in the very moment before it is gone.
        m_browser->disconnect(this);
        m_browser->deleteLater();
    }
    m_browser = nullptr;
    // The page may have refused the account the user picked without ever coming
    // back here, so what didn't work isn't tried the same way twice.
    m_startOver = !ok && !planRefused;
    m_askConsent = planRefused;
    emit finished(ok, message);
}

void ChatGptLogin::cancel() {
    if (m_browser)
        end(false, tr("The sign-in was cancelled."));
}

void ChatGptLogin::token(const std::function<void(const QString &, const QString &)> &done) {
    if (!signedIn()) {
        done({}, tr("Sign in with ChatGPT in Settings first."));
        return;
    }
    if (!m_access.isEmpty() && now() < m_accessUntil - kMargin) {
        done(m_access, {});
        return;
    }
    m_waiting << done;
    if (m_busy)
        return;
    m_busy = true;
    if (m_session.refresh.isEmpty())
        load();
    else
        renew();
}

void ChatGptLogin::refused(const QString &token) {
    if (token == m_access)
        m_access.clear();
}

void ChatGptLogin::load() {
    if (!m_secrets)
        return;
    const int session = m_sessionNumber;
    m_secrets->get(kProvider, [this, session, guard = QPointer<ChatGptLogin>(this)](const QString &value) {
        if (!guard || session != m_sessionNumber)
            return;
        m_session = parsed(value);
        if (m_session.refresh.isEmpty()) {
            tellWaiting({}, tr("Your ChatGPT sign-in couldn't be read from your keyring. Unlock it, or sign in again."));
            return;
        }
        emit changed();
        renew();
    });
}

void ChatGptLogin::renew() {
    const int session = m_sessionNumber;
    m_requests.postForm(m_places.token,
                        {{"grant_type", "refresh_token"},
                         {"client_id", m_session.client},
                         {"refresh_token", m_session.refresh},
                         {"resource", m_places.resource}},
                        kTimeout, [this, session](const JsonAnswer &answer) {
        if (session == m_sessionNumber)
            renewed(answer);
    });
}

void ChatGptLogin::renewed(const JsonAnswer &reply) {
    const QString access = reply.body.value("access_token").toString();
    if (!reply.ok() || access.isEmpty()) {
        const QString code = errorCode(reply.body);
        if (!isOver(code)) {
            tellWaiting({}, tr("OpenAI couldn't renew your sign-in right now. Try again in a moment."));
            return;
        }
        if (code == "invalid_client")
            m_startOver = true;
        forget();
        tellWaiting({}, tr("Your ChatGPT sign-in has ended. Sign in again in Settings."));
        emit changed();
        return;
    }
    if (reply.body.contains("scope") && !mayUsePlan(reply.body)) {
        forget();
        m_askConsent = true;
        tellWaiting({}, tr("Omargo may no longer use your ChatGPT plan. Sign in again and allow that."));
        emit changed();
        return;
    }

    m_access = access;
    m_accessUntil = now() + reply.body.value("expires_in").toInt(3600);
    const QString next = reply.body.value("refresh_token").toString();
    if (next.isEmpty() || next == m_session.refresh || !m_secrets) {
        tellWaiting(m_access, {});
        return;
    }
    // The one in the keyring is void from now on. Its replacement is safely
    // there before anything else happens, or a crash would mean signing in again.
    m_session.refresh = next;
    const int session = m_sessionNumber;
    m_secrets->set(kProvider, record(m_session),
                   [this, session, guard = QPointer<ChatGptLogin>(this)](bool, const QString &) {
        // A keyring that didn't take it is no reason to stop: this one is good
        // until Omargo closes, and the next one is offered to the keyring again.
        if (guard && session == m_sessionNumber)
            tellWaiting(m_access, {});
    });
}

void ChatGptLogin::tellWaiting(const QString &token, const QString &error) {
    m_busy = false;
    const auto waiting = std::exchange(m_waiting, {});
    for (const auto &done : waiting)
        done(token, error);
}

void ChatGptLogin::forget() {
    m_session = {};
    ++m_sessionNumber;
    m_access.clear();
    m_accessUntil = 0;
    m_settings->setProviderOption(kProvider, "signedIn", "");
    if (m_secrets)
        m_secrets->remove(kProvider);
}

void ChatGptLogin::signOut() {
    cancel();
    if (!signedIn())
        return;
    m_note.clear();
    // Signed out at once for whoever looks; OpenAI is told after that.
    if (m_session.refresh.isEmpty() && m_secrets) {
        m_secrets->get(kProvider, [this, guard = QPointer<ChatGptLogin>(this)](const QString &value) {
            const Session session = parsed(value);
            if (guard && !session.refresh.isEmpty())
                revoke(session, 2);
        });
    } else {
        revoke(m_session, 2);
    }
    forget();
    tellWaiting({}, tr("Sign in with ChatGPT in Settings first."));
    emit changed();
}

void ChatGptLogin::revoke(const Session &session, int triesLeft) {
    m_requests.postForm(m_places.revoke,
                        {{"token", session.refresh}, {"token_type_hint", "refresh_token"}, {"client_id", session.client}},
                        kTimeout, [this, session, triesLeft](const JsonAnswer &answer) {
        if (answer.ok())
            return;
        if (triesLeft > 0) {
            QTimer::singleShot(triesLeft == 2 ? 1000 : 4000, this, [this, session, triesLeft] {
                revoke(session, triesLeft - 1);
            });
            return;
        }
        if (signedIn())
            return;
        m_note = tr("You're signed out here, but OpenAI didn't confirm it. "
                    "You can disconnect Omargo in ChatGPT's own settings.");
        emit changed();
    });
}
