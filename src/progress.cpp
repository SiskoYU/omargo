#include "progress.h"

void Progress::add(const QString &kind, const QString &text, const QString &app) {
    if (m_deeds.size() == most) {
        beginRemoveRows({}, 0, 0);
        m_deeds.removeFirst();
        endRemoveRows();
    }
    beginInsertRows({}, count(), count());
    m_deeds.append({kind, text, app, QDateTime::currentDateTime()});
    endInsertRows();
    emit countChanged();
}

void Progress::clear() {
    if (m_deeds.isEmpty())
        return;
    beginResetModel();
    m_deeds.clear();
    endResetModel();
    emit countChanged();
}

QVariant Progress::data(const QModelIndex &index, int role) const {
    if (index.row() < 0 || index.row() >= m_deeds.size())
        return {};
    const Deed &deed = m_deeds[index.row()];
    switch (role) {
    case Kind: return deed.kind;
    case Text: return deed.text;
    case App: return deed.app;
    case Time: return deed.time;
    default: return {};
    }
}

QHash<int, QByteArray> Progress::roleNames() const { return {{Kind, "kind"}, {Text, "what"}, {App, "app"}, {Time, "time"}}; }
