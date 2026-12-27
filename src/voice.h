#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>

// Hold to talk: records the microphone with PipeWire's pw-record and has
// voxtype, Omarchy's own dictation, turn it into text on this PC. The microphone is
// open between start() and finish() or cancel(), and never otherwise.
class Voice : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available NOTIFY availableChanged)
    Q_PROPERTY(bool listening READ listening NOTIFY listeningChanged)
    // How loud it is, 0 to 1, for showing that it hears something.
    Q_PROPERTY(qreal level READ level NOTIFY levelChanged)

public:
    explicit Voice(const QString &recorder = {}, const QString &transcriber = {}, QObject *parent = nullptr);
    ~Voice() override;

    bool available() const;
    // What is missing, for the user: which program, and how to get it.
    QString missing() const;
    // What is spoken, as a code such as "nl". Knowing it beats guessing it from
    // a few words; empty leaves it to the user's own Voxtype settings.
    void setLanguage(const QString &code);
    // To choose from: {id, name, note}, the note being what its speakers call it.
    Q_INVOKABLE static QVariantList languages();
    bool listening() const { return m_listening; }
    qreal level() const { return m_level; }

    void start();
    // Stops the microphone and transcribes; ends in heard() or failed().
    void finish();
    void cancel();

signals:
    void availableChanged();
    void listeningChanged();
    void levelChanged();
    void heard(const QString &text);
    // Also when there was nothing but silence.
    void failed(const QString &message);

private:
    struct Private;
    Private *d = nullptr;
    bool m_listening = false;
    qreal m_level = 0;
};
