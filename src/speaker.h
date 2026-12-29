#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantList>

class CodexVoice;
class QProcess;
class Settings;

// Says answers aloud. With a program on this PC: Piper, which sounds like
// somebody, or else eSpeak NG, which sounds like a machine. Or with a voice of
// ChatGPT, for whoever has their answers from there anyway.
class Speaker : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available NOTIFY availableChanged)
    // The voices to choose from, as {id, name}. Empty when there is no choice.
    Q_PROPERTY(QVariantList voices READ voices NOTIFY availableChanged)
    Q_PROPERTY(bool speaking READ speaking NOTIFY speakingChanged)

public:
    struct Places {
        QStringList piper{"piper-tts", "piper"};
        QString espeak = "espeak-ng", player = "pw-play";
        // Where voices for Piper are looked for.
        QStringList voices;
        QString codex = "codex";
        int patience = 4000, idle = 75000; // Milliseconds, as in CodexVoice.
    };
    explicit Speaker(const Places &places, QObject *parent = nullptr);
    Speaker() : Speaker(usual()) {}
    ~Speaker() override;
    static Places usual();

    bool available() const { return m_available; }
    QVariantList voices() const { return m_voices; }
    // Whether what it says goes to OpenAI.
    bool usesCodex() const { return hasCodex() && m_chosen != "here" && !m_resting.isActive(); }
    bool speaking() const { return m_speaking; }
    // The last that was said, or is being said now.
    QString words() const { return m_words; }
    // What is spoken, as a code such as "nl"; empty means going by the text.
    void setLanguage(const QString &code) { m_language = code; }
    // Goes by what the user chose, now and from now on.
    void follow(const Settings *settings);

    // There will be something to say in a moment.
    void getReady();
    // Markdown, as the AI writes it. Whatever was being said stops for it. Here:
    // the words don't go to OpenAI, also when nothing on this PC can say them.
    void say(const QString &markdown, bool here = false);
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
    // The same for the last that was said, with what the voice made of it.
    bool mayHaveSaid(const QString &heard) const;

signals:
    void availableChanged();
    void speakingChanged();
    // What was to be said wasn't heard, or not all of it.
    void unheard();
    // For the debug log. Nothing that was said is in it.
    void noted(const QString &what);

private:
    void setSpeaking(bool speaking);
    void judge();
    // Whether there are ChatGPT's voices to choose from.
    bool hasCodex() const;
    CodexVoice *codexVoice();
    void codexFailed(const QString &why, bool lasting);
    // Whether there was still a voice on this PC to try.
    bool sayHere();
    void startPlayer(int rate);
    void play();
    void drop();
    QString voiceFor(const QString &language) const;
    void finished(QProcess *process);

    Places m_places;
    QString m_piper, m_espeak, m_player, m_language, m_words;
    QProcess *m_maker = nullptr, *m_playing = nullptr;
    bool m_available = false, m_speaking = false;

    bool m_here = false; // A voice on this PC.
    QString m_failed; // The program that couldn't say this one, so another is tried.
    QByteArray m_start; // Of eSpeak's sound file, until its samples begin.
    int m_rate = 0; // Of the samples from here, once that is known.
    bool m_answersFromCodex = false;
    QVariantList m_voices;
    QString m_transcript; // What ChatGPT's voice says that it said.
    QString m_codex, m_chosen;
    CodexVoice *m_voice = nullptr;
    bool m_awaited = false, m_begun = false; // More of its sound will come; some did.
    QTimer m_resting; // It just didn't work, so for a while it isn't tried.
};
