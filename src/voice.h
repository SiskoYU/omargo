#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <functional>

#include "microphone.h"

// What the user says. The microphone is open between start() and finish() or
// cancel(), and never otherwise. What sounds like speech is cut out of it, and
// voxtype, Omarchy's own dictation, turns that into text on this PC. An AI that
// hears gets the sound itself as well, and goes by that.
class Voice : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available NOTIFY availableChanged)
    Q_PROPERTY(bool listening READ listening NOTIFY listeningChanged)
    // Somebody is talking right now.
    Q_PROPERTY(bool speaking READ speaking NOTIFY speakingChanged)
    // How loud it is, 0 to 1, for showing that it hears something.
    Q_PROPERTY(qreal level READ level NOTIFY levelChanged)
    // Why it hears nothing although it listens: "taken" while another app
    // records, "muted" when the microphone gives no sound at all, or empty.
    Q_PROPERTY(QString obstacle READ obstacle NOTIFY obstacleChanged)

public:
    enum Mode {
        Held, // One thing is said, from start() to finish().
        Always, // Everything that is said, one after the other, until cancel().
    };
    struct Said {
        QString text; // Empty when only the sound is there.
        QByteArray sound; // As a WAV file.
        qint64 began = 0; // In milliseconds, as in now().
        // Nothing else could be heard on this PC in the meantime, so it was
        // somebody in the room and not a video.
        bool alone = true;
    };
    // The chance, 0 to 1, that these 10 ms are speech; samples as Microphone has them.
    using Detector = std::function<float(const qint16 *samples)>;
    static constexpr int frame = Microphone::rate / 100;

    explicit Voice(Microphone *microphone, const QString &transcriber = {}, const Detector &detector = {}, QObject *parent = nullptr);
    ~Voice() override;

    bool available() const;
    // What is missing, for the user: which program, and how to get it.
    QString missing() const;
    // What is spoken, as a code such as "nl". Knowing it beats guessing it from
    // a few words; empty leaves it to the user's own Voxtype settings.
    void setLanguage(const QString &code);
    // To choose from: {id, name, note}, the note being what its speakers call it.
    Q_INVOKABLE static QVariantList languages();
    // The AI takes the sound, so it also goes without Voxtype.
    void setSoundWillDo(bool will);
    // Voxtype is there, so that Said has a text.
    bool writes() const;
    Q_INVOKABLE bool canWrite() const { return writes(); }
    // How long a silence, in milliseconds, means that the user is done, going by
    // what they said until then.
    void setPatience(const std::function<int(const QString &text)> &patience);

    bool listening() const { return m_listening; }
    bool speaking() const { return m_speaking; }
    qreal level() const { return m_level; }
    QString obstacle() const { return m_obstacle; }
    static qint64 now();

    // It goes on when this comes after something that only interrupted it: what
    // it waits for then is what it waited for before.
    void start(Mode mode = Held, bool goesOn = false);
    // Closes the microphone; what was said so far still ends in heard(), or failed().
    void finish();
    void cancel();

signals:
    void availableChanged();
    void listeningChanged();
    void speakingChanged();
    void levelChanged();
    void obstacleChanged();
    void heard(const Voice::Said &said);
    // After Held also when there was nothing but silence. With Always it means
    // that listening is over.
    void failed(const QString &message);

private:
    struct Private;
    Private *d = nullptr;
    bool m_listening = false, m_speaking = false;
    qreal m_level = 0;
    QString m_obstacle;
};
