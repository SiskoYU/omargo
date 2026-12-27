#pragma once

#include <QObject>
#include <QQueue>
#include <QString>
#include <QStringList>

#include <functional>

class QProcess;

// Keys and sign-ins, in the desktop's keyring through secret-tool. A secret
// goes over standard input, never on a command line, where any program can read it.
class Secrets : public QObject {
    Q_OBJECT

public:
    explicit Secrets(const QString &program = {}, QObject *parent = nullptr);
    ~Secrets() override;

    bool available() const;
    // Each answers once, on this thread. A locked keyring asks the user itself,
    // which can take as long as they like.
    virtual void get(const QString &name, std::function<void(const QString &value)> done);
    virtual void set(const QString &name, const QString &value, std::function<void(bool ok, const QString &error)> done);
    virtual void remove(const QString &name, std::function<void()> done = {});

private:
    struct Job {
        QStringList arguments;
        QByteArray input;
        std::function<void(bool ok, const QByteArray &output)> done;
    };
    void add(const Job &job);
    void next();
    void finish(bool ok, const QByteArray &output);

    QString m_program;
    // One at a time: what is set last stays last, and a locked keyring asks once.
    QQueue<Job> m_jobs;
    QProcess *m_running = nullptr;
};
