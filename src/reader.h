#pragma once

#include <QImage>
#include <QObject>
#include <QPoint>
#include <QSize>
#include <QStringList>

#include <functional>

// Reads the words in a small piece of the screen with tesseract. It is the
// second opinion on what a click lands on, next to the model's own.
class Reader : public QObject {
    Q_OBJECT

public:
    explicit Reader(const QString &program = {}, QObject *parent = nullptr);

    bool available() const;
    // What there is to read at one place, and everything around it. Two things
    // that are as near as each other are on lines of their own.
    struct Found {
        QString at, around;
        // Of at, what is certainly written there: without what an icon was taken for.
        QString clear;
        // False when that is further away than the name of an icon is from it. Then
        // it is only the nearest there is.
        bool close = false;
    };
    // Answers once, with nothing when it takes longer than budget or fails.
    // The words next to the point count when they are on the same button: another
    // button in the same toolbar says nothing about this one.
    void readAt(const QImage &picture, const QPoint &point, std::function<void(const Found &)> done, int budget = 700);
    // Everything in it. Of a larger picture only the middle is read.
    void read(const QImage &picture, std::function<void(const QString &)> done, int budget = 700, const QSize &most = {800, 300});
    // The same for a whole dialog, which takes longer.
    void readDialog(const QImage &picture, std::function<void(const QString &)> done);

private:
    void recognise(const QImage &letters, const QStringList &also, int budget, std::function<void(const QString &)> done);
    void askLanguages();
    void languagesKnown(const QString &languages);

    QString m_program;
    // What to read with, "eng+nld", once tesseract has said what it has.
    QString m_languages;
    bool m_asked = false;
    QList<std::function<void()>> m_waiting;
};
