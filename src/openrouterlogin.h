#pragma once

#include <QObject>
#include <QString>
#include <QUrl>

#include <functional>

#include "jsonrequests.h"

class BrowserLogin;

// Signs in to OpenRouter in the browser and comes back with a key of the
// user's own: https://openrouter.ai/docs/guides/overview/auth/oauth
class OpenRouterLogin : public QObject {
    Q_OBJECT

public:
    struct Places {
        QUrl authorize{"https://openrouter.ai/auth"};
        QUrl exchange{"https://openrouter.ai/api/v1/auth/keys"};
        std::function<bool(const QUrl &url)> open;
    };
    explicit OpenRouterLogin(const Places &places, QObject *parent = nullptr);

    void signIn();
    void cancel();

signals:
    // The key, or why there is none.
    void finished(const QString &key, const QString &problem);

private:
    void end(const QString &key, const QString &problem);

    Places m_places;
    JsonRequests m_requests;
    BrowserLogin *m_browser = nullptr;
    int m_attempt = 0;
};
