#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QTimer>

#include <functional>

#include "foreground.h"
#include "types.h"

class Eyes;
class Hyprland;

// Looks out for words in a window, or for the end of a command in a terminal,
// without the AI, and says once how that went. What it read isn't kept.
class Lookout : public QObject {
    Q_OBJECT

public:
    struct Order {
        QStringList words; // Until one of these comes up,
        QStringList gone; // or until none of these is there any more.
        // Those of the words that say it already when it is about a part: "2 of 5 failed".
        QStringList inPart;
        // The one of the words that is to be pressed: only something that can be counts for it.
        QString button;
        Window window; // Invalid: whichever is in front at that moment.
        Foreground::Shell shell; // Valid: until its command ends, and no words.
        qint64 most = 10000;
        // Ends sooner when nothing that is read there has changed for this long, and it
        // doesn't say either that it is busy. 0: never.
        qint64 still = 0;
        bool calm = false; // For minutes or hours, so only now and then.
        // Whether it may read and tell now. Asked again after a while when not.
        std::function<bool()> ready = {};
    };
    struct Sight {
        enum What { Word, Gone, Ended, TooLate, Still, Closed } what = TooLate;
        QString word, text; // Which one, and what it was a part of.
        Window window;
        // All that is on show was read by then, and just one thing has this name.
        bool only = false;
        bool atOnce = false; // It was there the first time already.
        bool blind = false; // Not once was there anything to read.
    };

    // may says whether a window may be read at all, and is asked before and after
    // each time. every is how often tests want it, in milliseconds.
    Lookout(Hyprland *hyprland, Eyes *eyes, std::function<bool(const Window &)> may, int every = 0, QObject *parent = nullptr);

    void start(const Order &order, std::function<void(const Sight &)> done);
    // Without a word about it.
    void stop();
    bool isActive() const { return m_done != nullptr; }

    // The first of the words that is there, in the title or in a name. Empty when none is.
    static QString among(const QStringList &words, const QString &button, const QString &title, const QList<Element> &elements, QString *text = nullptr, const QStringList &inPart = {});
    static int called(const QString &name, const QList<Element> &elements);

private:
    void read();
    void weigh(const Window &window, const QList<Element> &elements, bool complete);
    void rest(qint64 took = 0);
    void end(Sight sight);

    Hyprland *m_hyprland;
    Eyes *m_eyes;
    std::function<bool(const Window &)> m_may;
    int m_every;
    Order m_order;
    std::function<void(const Sight &)> m_done;
    QTimer m_rest;
    QElapsedTimer m_since, m_same;
    size_t m_shown = 0; // What was read the last time, in short.
    // Goes up with every start and stop: an answer that is late belongs to an older one.
    int m_turn = 0;
    int m_readings = 0, m_without = 0;
    quint64 m_work = 0; // Of the shell, the time before.
    bool m_there = false, m_anything = false, m_closed = false;
    QString m_reading; // The window that is read now. Empty when it closed meanwhile.
};
