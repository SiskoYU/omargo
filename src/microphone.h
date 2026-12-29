#pragma once

#include <QList>
#include <QObject>

// What the microphone hears, while it is open and never otherwise. Voice makes
// words of it; the tests put a pretended one in its place.
class Microphone : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;
    static constexpr int rate = 48000; // Samples a second, on one channel.

    // Apps that record already are no reason to wait. Again: it was open a moment
    // ago, and those that came after that still are one.
    virtual void open(bool again = false) = 0;
    virtual void close() = 0;
    // Something on this PC makes a sound, so not all that is heard is the user.
    virtual bool playing() const { return false; }
    // Omargo itself is about to: what the speakers do has to be taken out from
    // the first word on.
    virtual void expectSound(bool) {}
    // Whether that is being taken out right now.
    virtual bool withoutEcho() const { return false; }

signals:
    void sound(const QList<qint16> &samples);
    // Another app started to use a microphone while this one was open, for a
    // call or for dictation, or the last one that did is done with it.
    void shared(bool elsewhere);
    // It can't go on. It is closed by then.
    void lost();
};
