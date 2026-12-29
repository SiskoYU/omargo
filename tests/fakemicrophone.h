#pragma once

#include <QCoreApplication>
#include <QRandomGenerator>
#include <QtMath>

#include "microphone.h"

// A microphone that hears what a test plays to it.
class FakeMicrophone : public Microphone {
public:
    using Sound = QList<qint16>;

    void open(bool again = false) override {
        ++opened;
        goesOn = again;
        isOpen = !broken;
        if (broken)
            QMetaObject::invokeMethod(this, [this] { emit lost(); }, Qt::QueuedConnection);
    }
    void close() override { isOpen = false; }
    bool playing() const override { return others; }
    void expectSound(bool expected) override { expects = expected; }
    bool withoutEcho() const override { return echoless; }

    // In pieces of 40 ms, as PipeWire gives it, but without the wait.
    void play(const Sound &some) {
        for (qsizetype at = 0; at < some.size() && isOpen; at += rate / 25) {
            emit sound(some.mid(at, rate / 25));
            QCoreApplication::processEvents();
        }
    }
    // As a voice does: something is said, and then it is quiet.
    void say(qreal seconds = 1, qreal quiet = 2) { play(hiss(0.2) + voice(seconds) + hiss(quiet)); }

    // The hiss of a quiet room, in seconds.
    static Sound hiss(qreal seconds, int amplitude = 20) {
        QRandomGenerator random(7);
        Sound samples(qRound(seconds * rate));
        for (qint16 &sample : samples)
            sample = random.bounded(-amplitude, amplitude + 1);
        return samples;
    }
    // Something as loud as a voice, going up and down four times a second as
    // syllables do.
    static Sound voice(qreal seconds) {
        Sound samples(qRound(seconds * rate));
        for (int i = 0; i < samples.size(); ++i)
            samples[i] = 7000 * (0.6 + 0.4 * qSin(2 * M_PI * 4 * i / rate)) * qSin(2 * M_PI * 180 * i / rate);
        return samples;
    }
    // In place of RNNoise, which isn't taken in by a hum.
    static float detect(const qint16 *samples) {
        qreal sum = 0;
        for (int i = 0; i < rate / 100; ++i)
            sum += qreal(samples[i]) * samples[i];
        return std::sqrt(sum / (rate / 100)) > 700 ? 1 : 0;
    }

    bool isOpen = false, goesOn = false, broken = false, others = false, expects = false, echoless = false;
    int opened = 0;
};
