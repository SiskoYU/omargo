#include "english.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>

English::English(QObject *parent) : QTranslator(parent) {
    QFile file(":/plurals.json");
    if (!file.open(QIODevice::ReadOnly))
        return;
    const QJsonObject plurals = QJsonDocument::fromJson(file.readAll()).object();
    for (auto text = plurals.begin(); text != plurals.end(); ++text)
        m_one.insert(text.key().toUtf8(), text.value().toString());
}

QString English::translate(const char *, const char *sourceText, const char *, int n) const {
    // Nothing found means the text as it is in the source.
    return n == 1 ? m_one.value(sourceText) : QString();
}

QLocale English::locale() { return QLocale(QLocale::English, QLocale::system().territory()); }
