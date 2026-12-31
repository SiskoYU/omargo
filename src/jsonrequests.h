#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPair>
#include <QString>
#include <QUrl>

#include <functional>

struct JsonAnswer {
    int status = 0; // 0 when nobody answered.
    QJsonObject body;

    bool ok() const { return status >= 200 && status < 300; }
};

// Short requests to AI services that answer in JSON: model lists and sign-ins.
// Each is answered once, on this thread, or never when this object goes first.
class JsonRequests : public QObject {
    Q_OBJECT

public:
    using Done = std::function<void(const JsonAnswer &answer)>;
    using Headers = QList<QPair<QByteArray, QByteArray>>;
    using Fields = QList<QPair<QString, QString>>;

    explicit JsonRequests(QObject *parent = nullptr);

    void get(const QUrl &url, const Headers &headers, int timeout, const Done &done);
    void postJson(const QUrl &url, const QJsonObject &body, const Headers &headers, int timeout, const Done &done);
    void postForm(const QUrl &url, const Fields &fields, int timeout, const Done &done);

    // Connects, for a request that comes in a moment.
    void warmUp(const QUrl &url);

    // Whether an address stays on this PC, where no proxy has any business.
    static bool isThisPc(const QUrl &address);
    static Headers bearer(const QString &key);
    // As in a web form or an address, with everything but letters and digits escaped.
    static QByteArray encoded(const Fields &fields);

private:
    QNetworkAccessManager &network(const QUrl &url) { return isThisPc(url) ? m_here : m_network; }
    void watch(QNetworkReply *reply, const Done &done);

    QNetworkAccessManager m_network, m_here;
};
