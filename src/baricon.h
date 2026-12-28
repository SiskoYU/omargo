#pragma once

#include <QObject>
#include <QString>

// Omargo's icon in Omarchy's bar: a plugin for the shell that comes along with
// Omargo, and is only there when the user wants it to be.
class BarIcon : public QObject {
    Q_OBJECT
    // There is an Omarchy whose bar can show it.
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool shown READ shown NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    // Why that didn't work, or empty.
    Q_PROPERTY(QString problem READ problem NOTIFY changed)

public:
    struct Places {
        QString plugin; // The folder that comes with Omargo; empty when it isn't installed.
        QString config; // ~/.config/omarchy
        QString omarchy = "omarchy", shell = "omarchy-shell";
    };
    explicit BarIcon(const Places &places, QObject *parent = nullptr);
    BarIcon() : BarIcon(usual()) {}
    static Places usual();

    bool available() const;
    bool shown() const { return m_shown; }
    bool busy() const { return m_busy; }
    QString problem() const { return m_problem; }

    Q_INVOKABLE void set(bool shown);
    // The user can also move or remove it with Omarchy's own settings.
    Q_INVOKABLE void refresh();

signals:
    void changed();

private:
    // One after the other, as long as they go well.
    void run(QList<QStringList> commands, bool wanted);
    // The shell writes its settings a moment after it has said yes.
    void await(bool wanted, const QString &said, int tries);
    void finish(const QString &problem);
    QString link() const { return m_places.config + "/plugins/omargo.status"; }

    Places m_places;
    bool m_shown = false, m_busy = false;
    QString m_problem;
};
