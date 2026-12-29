#pragma once

#include <QList>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>
#include <optional>

#include "binds.h"

// Records the screen with Omarchy's own recorder, by saying whether it has to begin or
// to end. The desktop's key for it does the one or the other, or opens a menu.
class Recorder : public QObject {
    Q_OBJECT

public:
    struct Outcome {
        bool ok = false;
        bool already = false; // It ran already, or there was none to end.
        QString file; // What was recorded, once it is there.
        QString error; // For the user.
    };
    using Done = std::function<void(const Outcome &)>;

    // Tests pass a command of their own; otherwise it is Omarchy's. After patience
    // milliseconds somebody is told how it stands, also when that isn't the end of it.
    explicit Recorder(const QString &command = QStringLiteral("omarchy-capture-screenrecording"), int patience = 12000, QObject *parent = nullptr);
    // Whatever is being saved right now is saved.
    ~Recorder() override;

    // What it can do here, to go with the desktop's shortcuts. Nothing without Omarchy.
    QList<Binds::Bind> offers() const;
    // own is that of one of the offers. done comes once, and later than this returns.
    void run(const QString &own, Done done);
    // The recording that is about to begin, if any, isn't wanted after all: it doesn't
    // begin, or ends as soon as it can. When it doesn't end, somebody has to know.
    void giveUp(std::function<void()> goesOn);

private:
    void ask(std::function<void(std::optional<bool> records)> then);
    void start(const QStringList &with, Done done);
    void stop(Done done);
    QProcess *begin(const QStringList &line);
    QString command() const;

    QString m_name;
    int m_patience;
    // What to do when the recording that begins now isn't wanted anymore. There for as
    // long as one begins.
    struct Beginning {
        bool wanted = true;
        std::function<void()> goesOn;
    };
    std::shared_ptr<Beginning> m_beginning;
    QList<QPointer<QProcess>> m_working;
};
