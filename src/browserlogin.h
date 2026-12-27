#pragma once

#include <QObject>
#include <QString>
#include <QTcpServer>
#include <QTimer>
#include <QUrlQuery>

// What every sign-in through the browser shares: a page on this PC, for
// 127.0.0.1 only, that the browser comes back to with the answer, and the
// secrets that prove the answer belongs to this sign-in (PKCE).
class BrowserLogin : public QObject {
    Q_OBJECT

public:
    // Only one address is listened for, such as "/auth/callback".
    explicit BrowserLogin(const QString &path, QObject *parent = nullptr);

    // Opens a free port. It closes after the one answer, or after five minutes.
    bool listen(int lifetime = 5 * 60 * 1000);
    quint16 port() const { return m_port; }
    QString state() const { return m_state; }
    QString verifier() const { return m_verifier; }
    QString challenge() const;

    // Random letters and digits nobody can guess, fit for an address.
    static QString random();

signals:
    // One of these, once. The answer has the right state, but can still be a no:
    // look for "error".
    void answered(const QUrlQuery &answer);
    void failed(const QString &message);

private:
    void accept();
    void read(QTcpSocket *socket);
    void close();

    QString m_path;
    QString m_state = random();
    QString m_verifier = random();
    QTcpServer m_server;
    QTimer m_lifetime;
    quint16 m_port = 0;
};
