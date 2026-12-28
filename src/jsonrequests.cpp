#include "jsonrequests.h"

#include <QHostAddress>
#include <QJsonDocument>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>

namespace {

// Far more than the longest list of models; what sends more isn't sending one.
const qint64 kLargestAnswer = 16 * 1024 * 1024;

QNetworkRequest request(const QUrl &url, const JsonRequests::Headers &headers, int timeout) {
    QNetworkRequest request(url);
    for (const auto &header : headers)
        request.setRawHeader(header.first, header.second);
    request.setRawHeader("Accept", "application/json");
    request.setHeader(QNetworkRequest::UserAgentHeader, "Omargo");
    // A key or a sign-in is for the server it was given to and no other, so
    // nothing is followed elsewhere.
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setTransferTimeout(timeout);
    return request;
}

} // namespace

JsonRequests::JsonRequests(QObject *parent) : QObject(parent) { m_here.setProxy(QNetworkProxy::NoProxy); }

bool JsonRequests::isThisPc(const QUrl &address) {
    const QString host = address.host();
    const QHostAddress ip(host);
    return host == "localhost" || host.endsWith(".localhost") || ip.isLoopback() || ip == QHostAddress::AnyIPv4
        || ip == QHostAddress::AnyIPv6;
}

JsonRequests::Headers JsonRequests::bearer(const QString &key) {
    return key.isEmpty() ? Headers() : Headers{{"Authorization", "Bearer " + key.toUtf8()}};
}

QByteArray JsonRequests::encoded(const Fields &fields) {
    QByteArrayList parts;
    for (const auto &field : fields)
        parts << QUrl::toPercentEncoding(field.first) + "=" + QUrl::toPercentEncoding(field.second);
    return parts.join('&');
}

void JsonRequests::get(const QUrl &url, const Headers &headers, int timeout, const Done &done) {
    watch(network(url).get(request(url, headers, timeout)), done);
}

void JsonRequests::postJson(const QUrl &url, const QJsonObject &body, const Headers &headers, int timeout,
                            const Done &done) {
    QNetworkRequest post = request(url, headers, timeout);
    post.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    watch(network(url).post(post, QJsonDocument(body).toJson(QJsonDocument::Compact)), done);
}

void JsonRequests::postForm(const QUrl &url, const Fields &fields, int timeout, const Done &done) {
    QNetworkRequest post = request(url, {}, timeout);
    post.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");
    watch(network(url).post(post, encoded(fields)), done);
}

void JsonRequests::watch(QNetworkReply *reply, const Done &done) {
    connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 received) {
        if (received > kLargestAnswer)
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [reply, done] {
        reply->deleteLater();
        JsonAnswer answer;
        // An answer that broke off halfway is no answer, whatever its status said.
        const bool whole = reply->error() == QNetworkReply::NoError || reply->error() >= QNetworkReply::ContentAccessDenied;
        if (whole) {
            answer.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            answer.body = QJsonDocument::fromJson(reply->readAll()).object();
        }
        done(answer);
    });
}
