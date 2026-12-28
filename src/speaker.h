#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

class QProcess;

// Says answers aloud, with a program on this PC: Piper, which sounds like
// somebody, or else eSpeak NG, which sounds like a machine.
class Speaker : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available NOTIFY availableChanged)
    Q_PROPERTY(bool speaking READ speaking NOTIFY speakingChanged)

public:
    struct Places {
        QStringList piper{"piper-tts", "piper"};
        QString espeak = "espeak-ng", player = "pw-play";
        // Where voices for Piper are looked for.
        QStringList voices;
    };
    explicit Speaker(const Places &places, QObject *parent = nullptr);
    Speaker() : Speaker(usual()) {}
    ~Speaker() override;
    static Places usual();

    bool available() const { return m_available; }
    bool speaking() const { return m_speaking; }
    // The last that was said, or is being said now.
    QString words() const { return m_words; }
    // What is spoken, as a code such as "nl"; empty means going by the text.
    void setLanguage(const QString &code) { m_language = code; }

    // Markdown, as the AI writes it. Whatever was being said stops for it.
    void say(const QString &markdown);
    void stop();
    // Programs or voices may have been added since.
    Q_INVOKABLE void lookAgain();

    // As somebody would read it out: without the marks, the links' addresses
    // and what is only there to be copied.
    static QString aloud(const QString &markdown);
    // Whether hearing it isn't enough: code, a table, a link, or a lot.
    static bool isForReading(const QString &markdown);
    // The language a text seems to be in, or empty.
    static QString languageOf(const QString &text);
    // What the microphone heard is what was being said: the end of it, or a part.
    static bool isEcho(const QString &heard, const QString &said);

signals:
    void availableChanged();
    void speakingChanged();

private:
    void setSpeaking(bool speaking);
    QString voiceFor(const QString &language) const;
    void finished(QProcess *process);

    Places m_places;
    QString m_piper, m_espeak, m_player, m_language, m_words;
    QProcess *m_maker = nullptr, *m_playing = nullptr;
    bool m_available = false, m_speaking = false;
};
