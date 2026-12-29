#pragma once

#include <QAbstractListModel>
#include <QDateTime>
#include <QList>

// What Omargo did for the task that is under way, for the user to follow along,
// also when no history is kept. It is only in memory, and only of this task.
class Progress : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    // The kind of the newest.
    Q_PROPERTY(QString last READ last NOTIFY countChanged)

public:
    // kind is one of History's: step, confirmed, declined, unanswered, refused,
    // stopped, problem. text is as short as it is there, and app may be empty.
    struct Deed {
        QString kind, text, app;
        QDateTime time;
    };
    enum Role { Kind = Qt::UserRole + 1, Text, App, Time };

    using QAbstractListModel::QAbstractListModel;

    void add(const QString &kind, const QString &text, const QString &app = {});
    void clear();

    int count() const { return int(m_deeds.size()); }
    QString last() const { return m_deeds.isEmpty() ? QString() : m_deeds.last().kind; }
    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : count(); }
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    // More than anybody reads back; the oldest go first.
    static constexpr int most = 100;

signals:
    void countChanged();

private:
    QList<Deed> m_deeds;
};
