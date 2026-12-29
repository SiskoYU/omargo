#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <functional>

class CodexServer;
class SoundLink;

// Reads a text aloud with one of ChatGPT's voices, through the user's own Codex
// and on their plan. The words go to OpenAI, so who uses this sees to it that
// they may.
//
// What talks there is a model that would rather have a conversation. So it is
// told to say what a program wrote, it is held to the words of that, and
// whatever it would have Codex do ends it.
class CodexVoice : public QObject {
    Q_OBJECT

public:
    struct Options {
        QString program = "codex", voice = "marin";
        int patience = 4000; // Milliseconds in which there has to be something to hear.
        int idle = 75000; // After this long without a word it hangs up.
    };
    // What OpenAI calls them.
    static QStringList voices();

    explicit CodexVoice(const Options &options, QObject *parent = nullptr);
    ~CodexVoice() override;
    const Options &options() const { return m_options; }

    // Makes the connection, because there will be something to say soon.
    void getReady();
    // Whatever was being said makes way for it.
    void say(const QString &text);
    void stop();
    bool isConnected() const { return m_live; }
    // What OpenAI says that was said.
    QString said() const { return m_said; }

    // How what is said goes with the text so far. Numbers, signs and abbreviations
    // are read out as words that aren't in it.
    struct Match {
        bool begun = false; // These are its words.
        bool whole = false; // All of them were said, and no "not" was lost or added.
        bool beyond = false; // And then it went on, with words of its own.
        bool astray = false; // It is saying something else.
        int strange = 0, missing = 0; // Words that aren't in the text, or weren't said.
    };
    static Match match(const QString &text, const QString &said, bool ended);

signals:
    // Samples as SoundLink has them, from the first word on.
    void heard(const QByteArray &samples);
    // That was all of it.
    void finished();
    // Nothing comes, or nothing more. Why is for the debug log, with nothing of
    // the user in it. Lasting: trying again soon won't help either.
    void failed(const QString &why, bool lasting);
    void noted(const QString &what);

private:
    void open();
    void close();
    void ask(const QString &method, const QJsonObject &params, std::function<void(const QJsonObject &result, const QJsonObject &error)> then);
    void startThread();
    void startTalking();
    void sendText();
    void receive(const QJsonObject &message);
    void transcribed(bool ended);
    void take(const QByteArray &samples, bool loud);
    void pass(const QByteArray &samples);
    bool isOver() const;
    void finish(bool ended);
    void rest();
    void outOfPatience();
    void fail(const QString &why, bool lasting);

    Options m_options;
    CodexServer *m_server = nullptr;
    SoundLink *m_link = nullptr;
    QString m_thread, m_offer;
    bool m_live = false; // OpenAI has answered the call.
    bool m_onPlan = false; // Codex is signed in with one.

    QString m_text, m_said;
    bool m_sent = false; // The text was handed over, and is being said.
    bool m_ending = false; // All of it was heard, but over there it isn't over yet.
    bool m_loud = false; // There was something to hear.
    bool m_passed = false; // And it was passed on.
    Match m_match;
    QByteArray m_held; // Heard before it was clear that it is the text.
    // For how many bytes there was nothing to hear since the last of it was known,
    // and since it went beyond the text.
    int m_hush = 0, m_extra = 0;
    QElapsedTimer m_since;
    QTimer m_patience, m_idle;
};
