#include "openrouterlogin.h"

#include <QDesktopServices>

#include "browserlogin.h"

OpenRouterLogin::OpenRouterLogin(const Places &places, QObject *parent) : QObject(parent), m_places(places) {
    if (!m_places.open)
        m_places.open = [](const QUrl &url) { return QDesktopServices::openUrl(url); };
}

void OpenRouterLogin::signIn() {
    cancel();
    const int attempt = ++m_attempt;
    m_browser = new BrowserLogin("/callback", this);
    if (!m_browser->listen()) {
        end({}, tr("Omargo couldn't open a port on this PC for your browser to come back to."));
        return;
    }
    connect(m_browser, &BrowserLogin::failed, this, [this](const QString &message) { end({}, message); });
    connect(m_browser, &BrowserLogin::answered, this, [this, attempt](const QUrlQuery &answer) {
        const QString code = answer.queryItemValue("code", QUrl::FullyDecoded);
        if (code.isEmpty()) {
            end({}, tr("You didn't allow it, so nothing was changed."));
            return;
        }
        m_requests.postJson(m_places.exchange,
                            {{"code", code}, {"code_verifier", m_browser->verifier()}, {"code_challenge_method", "S256"}},
                            {}, 20000, [this, attempt](const JsonAnswer &answer) {
            if (attempt != m_attempt)
                return;
            const QString key = answer.body.value("key").toString();
            if (answer.status == 0)
                end({}, tr("OpenRouter can't be reached. Check your internet connection and try again."));
            else if (!answer.ok() || key.isEmpty())
                end({}, tr("OpenRouter couldn't sign you in. Try again."));
            else
                end(key, {});
        });
    });

    // OpenRouter knows this PC as localhost; browsers find the port on 127.0.0.1 with it.
    QUrl url = m_places.authorize;
    url.setQuery(QString::fromLatin1(JsonRequests::encoded(
                     {{"callback_url", QString("http://localhost:%1/callback").arg(m_browser->port())},
                      {"code_challenge", m_browser->challenge()},
                      {"code_challenge_method", "S256"},
                      {"state", m_browser->state()},
                      {"key_label", "Omargo"}})),
                 QUrl::StrictMode);
    if (!m_places.open(url))
        end({}, tr("Omargo couldn't open your browser."));
}

void OpenRouterLogin::cancel() {
    if (m_browser)
        end({}, tr("The sign-in was cancelled."));
}

void OpenRouterLogin::end(const QString &key, const QString &problem) {
    ++m_attempt;
    if (m_browser) {
        // The browser can come back in the very moment before it is gone.
        m_browser->disconnect(this);
        m_browser->deleteLater();
    }
    m_browser = nullptr;
    emit finished(key, problem);
}
