#pragma once

#include <QObject>
#include <QStringList>

// Chromium, Chrome and the like only tell other programs what is on a web page
// when they were started with a word for it. Their launchers here read such
// words from a file of the user's own, and this puts it in there or takes it
// out again, only ever because the user switched it. Where it was there before,
// it stays when the others go.
class Browsers : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available NOTIFY changed)
    // All of them do, from their next start on.
    Q_PROPERTY(bool telling READ telling NOTIFY changed)
    Q_PROPERTY(QString names READ names NOTIFY changed)
    // Why that didn't work, or empty.
    Q_PROPERTY(QString problem READ problem NOTIFY changed)

public:
    struct Places {
        QString config; // ~/.config
        QStringList programs; // Where launchers are.
    };
    explicit Browsers(const Places &places, QObject *parent = nullptr);
    Browsers() : Browsers(usual()) {}
    static Places usual();

    bool available() const { return !m_found.isEmpty(); }
    bool telling() const { return m_telling; }
    QString names() const;
    QString problem() const { return m_problem; }

    Q_INVOKABLE void set(bool telling);
    // The user can also install one, or edit such a file.
    Q_INVOKABLE void refresh();

signals:
    void changed();

private:
    struct Browser {
        QString name, file;
    };
    // Names those that this put it in for, and is kept beside Omargo's settings.
    QString added() const { return m_places.config + "/omargo/browsers"; }
    Places m_places;
    QList<Browser> m_found;
    bool m_telling = false;
    QString m_problem;
};
