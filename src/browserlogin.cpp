#include "browserlogin.h"

#include <QCryptographicHash>
#include <QRandomGenerator>
#include <QTcpSocket>
#include <QUrl>

namespace {

const int kLongestRequest = 32 * 1024;
const int kReadTimeout = 10000;

void reply(QTcpSocket *socket, const QByteArray &status, const QString &text) {
    const QByteArray page = "<!doctype html><html><head><meta charset=\"utf-8\"><title>Omargo</title></head><body><p>"
        + text.toHtmlEscaped().toUtf8() + "</p></body></html>";
    socket->write("HTTP/1.1 " + status
                  + "\r\nContent-Type: text/html; charset=utf-8"
                    "\r\nContent-Length: " + QByteArray::number(page.size())
                  + "\r\nCache-Control: no-store"
                    "\r\nContent-Security-Policy: default-src 'none'"
                    "\r\nReferrer-Policy: no-referrer"
                    "\r\nConnection: close\r\n\r\n" + page);
    socket->disconnectFromHost();
}

} // namespace

BrowserLogin::BrowserLogin(const QString &path, QObject *parent) : QObject(parent), m_path(path) {
    connect(&m_server, &QTcpServer::newConnection, this, &BrowserLogin::accept);
    m_lifetime.setSingleShot(true);
    connect(&m_lifetime, &QTimer::timeout, this, [this] {
        close();
        emit failed(tr("The sign-in took too long. Try again."));
    });
}

QString BrowserLogin::random() {
    quint32 bytes[8];
    QRandomGenerator::system()->fillRange(bytes);
    return QByteArray(reinterpret_cast<const char *>(bytes), sizeof bytes)
        .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
}

QString BrowserLogin::challenge() const {
    return QCryptographicHash::hash(m_verifier.toLatin1(), QCryptographicHash::Sha256)
        .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
}

bool BrowserLogin::listen(int lifetime) {
    if (!m_server.listen(QHostAddress(QHostAddress::LocalHost), 0))
        return false;
    m_port = m_server.serverPort();
    m_lifetime.start(lifetime);
    return true;
}

void BrowserLogin::close() {
    m_server.close();
    m_lifetime.stop();
}

void BrowserLogin::accept() {
    while (QTcpSocket *socket = m_server.nextPendingConnection()) {
        socket->setParent(this);
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] { read(socket); });
        // A browser opens spare connections it may never use.
        QTimer::singleShot(kReadTimeout, socket, &QTcpSocket::abort);
    }
}

void BrowserLogin::read(QTcpSocket *socket) {
    const QByteArray request = socket->peek(kLongestRequest);
    if (!request.contains("\r\n\r\n")) {
        if (request.size() >= kLongestRequest)
            socket->abort();
        return;
    }
    socket->readAll();
    socket->disconnect(this);
    // Whoever wanted the answer is done with this object as soon as it has one,
    // while the page still has to reach the browser. The socket cleans up after itself.
    socket->setParent(nullptr);

    const QByteArrayList parts = request.left(request.indexOf('\r')).split(' ');
    const QUrl url = parts.size() == 3 ? QUrl::fromEncoded(parts[1], QUrl::StrictMode) : QUrl();
    if (parts.value(0) != "GET" || url.path() != m_path || !m_server.isListening()) {
        reply(socket, "404 Not Found", tr("There is nothing here."));
        return;
    }

    close();
    const QUrlQuery answer(url);
    const QString state = answer.queryItemValue("state", QUrl::FullyDecoded);
    if (state == m_state) {
        reply(socket, "200 OK", tr("Back to Omargo. You can close this tab."));
        emit answered(answer);
    } else if (state.isEmpty() && !answer.hasQueryItem("code")) {
        // OpenRouter comes back without the state when the user says no.
        reply(socket, "200 OK", tr("Nothing was changed. You can close this tab."));
        emit failed(tr("You didn't allow it, so nothing was changed."));
    } else {
        reply(socket, "400 Bad Request", tr("This doesn't belong to Omargo's sign-in. You can close this tab."));
        emit failed(tr("The answer didn't belong to this sign-in, so Omargo ignored it. Try again."));
    }
}
