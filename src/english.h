#pragma once

#include <QHash>
#include <QTranslator>

// Omargo speaks English. All there is to look up is the form of a counted text,
// tr("%n steps", "", count), which plurals.json lists for one of them.
class English : public QTranslator {
    Q_OBJECT

public:
    explicit English(QObject *parent = nullptr);

    bool isEmpty() const override { return m_one.isEmpty(); }
    QString translate(const char *context, const char *sourceText, const char *disambiguation = nullptr,
                      int n = -1) const override;

    // English words, with the clock and the numbers the way the user's own
    // region writes them.
    static QLocale locale();

private:
    QHash<QByteArray, QString> m_one;
};
