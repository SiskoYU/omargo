#pragma once

#include <QImage>
#include <QObject>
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
    // Answers once, with nothing when it takes longer than budget or fails.
    // Of a larger picture only the middle is read.
    void read(const QImage &picture, std::function<void(const QString &)> done, int budget = 700, const QSize &most = {800, 300});
    // The same for a whole dialog, which takes longer.
    void readDialog(const QImage &picture, std::function<void(const QString &)> done) { read(picture, std::move(done), 1500, {2400, 1000}); }

private:
    void askLanguages();
    void languagesKnown(const QString &languages);

    QString m_program;
    // What to read with, "eng+nld", once tesseract has said what it has.
    QString m_languages;
    bool m_asked = false;
    QList<std::function<void()>> m_waiting;
};
