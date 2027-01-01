#pragma once

#include <QElapsedTimer>
#include <QJsonValue>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QPointer>
#include <QTimer>
#include <QUrl>

#include <functional>
#include <optional>

#include "engine.h"
#include "eventstream.h"

class QNetworkReply;

// What the engines that speak HTTP have in common: the conversation, the turn
// with its tool calls, and a request that is given up on, tried once more, or
// explained in words the user understands. Each of them only knows how its own
// provider wants a request written and an answer read.
//
// Nothing is emitted from within send() or answerTool(), only later.
class HttpEngine : public Engine {
    Q_OBJECT

public:
    HttpEngine(const QUrl &address, QObject *parent = nullptr);
    ~HttpEngine() override;

    void setUp(const QString &instructions, const QJsonArray &tools) override;
    void warmUp() override;
    void send(const Message &message) override;
    void answerTool(const QString &callId, const Message &result, bool ok) override;
    void steer(const Message &message) override;
    void interrupt() override;
    void leaveAtDone(const QString &words) override;
    void reset() override;
    bool busy() const override { return m_busy; }
    bool brokeDown() const override { return m_down; }
    qint64 idle() const override { return m_history.isEmpty() || !m_said.isValid() ? -1 : m_said.elapsed(); }
    void sendApart(const QString &instructions, const QJsonArray &tools, const Message &message) override;
    void remember(const QString &asked, const QString &outcome) override;
    int proposed() const override { return m_history.isEmpty() ? 0 : int(m_history.last().calls.size()); }
    Timing timing() const override { return m_timing; }

    // How long the server may say nothing at all before the turn fails.
    void setPatience(int milliseconds) { m_patience = milliseconds; }

protected:
    struct Call {
        QString id;
        QString name;
        QJsonObject arguments;
        // What the provider sent along and wants back with the call.
        QJsonObject extra;
        // The model wrote arguments nobody can read: it hears so, and the app
        // never sees the call.
        bool broken = false;
        bool answered = false;
        bool ok = true;
        Message result;
    };
    // One step of the conversation: something the user said, or an answer of
    // the model with the results of the tools it called.
    struct Entry {
        bool fromUser = false;
        // The user's words and pictures, or the text of the answer. A picture
        // without data was left out to keep requests small.
        Message message;
        QList<Call> calls;
        // What the user added while those tools ran.
        QString note;
        // The answer exactly as the provider sent it, for those that want it back like that.
        QJsonArray raw;
        QJsonObject extra;
    };
    struct ServerError {
        int status = 0;
        QString code;
        QString type;
        QString message;
        bool mentions(std::initializer_list<const char *> words) const;
    };
    struct Trouble {
        Problem problem = Problem::Failed;
        QString message;
        // It may well be gone a moment later, so once more is worth it.
        bool passing = false;
        // The server itself is in trouble, whatever it was asked.
        bool down = false;
    };

    // What to call the other side: "Ollama", "Claude".
    virtual QString service() const = 0;
    virtual QString model() const = 0;
    virtual bool local() const { return false; }
    // Of those on the user's own network, only one on this very PC.
    bool isHere() const;
    // How many pictures go along at most, and how many are left when there are
    // more. For a local model that depends on the room there is, see trimPictures().
    virtual int mostPictures() const { return 6; }
    virtual int keptPictures() const { return 3; }
    // How many tokens a request may be, answer included, when that is known.
    virtual int room() const { return 0; }
    virtual void authorize(std::function<void(const QString &secret, const QString &error)> done) = 0;
    virtual bool needsKey() const { return true; }
    virtual QUrl endpoint() const = 0;
    virtual void dress(QNetworkRequest *request, const QString &secret) const = 0;
    virtual QJsonObject body() const = 0;
    virtual EventStream::Format format() const { return EventStream::Events; }

    // An answer: begin(), read() for each event, and complete() from there, or
    // closed() when the server ended it without saying so.
    virtual void begin() = 0;
    virtual void read(const EventStream::Event &event) = 0;
    virtual void closed() {}
    virtual void heat();
    virtual Trouble explain(const ServerError &error) const;
    // What to say when even one request is too much, if something can be done about it.
    virtual QString tooLong() const { return {}; }

    QUrl under(const QString &path) const;
    const QList<Entry> &history() const { return m_history; }
    const QString &instructions() const { return m_instructions; }
    const QJsonArray &tools() const { return m_tools; }
    bool knowsTool(const QString &name) const;
    // Posts something nobody waits for, to have the server get ready.
    QNetworkReply *postQuietly(const QUrl &url, const QJsonObject &body, const QString &secret);
    // What the next request begins with, as a request of its own, for a server that remembers
    // what it has read and hasn't had this yet. Empty where that is no use.
    virtual QJsonObject opening() const { return {}; }
    // Has it read that while nobody waits for it.
    void readAhead();

    // For read() and closed(). Any of these can end in the app's own code,
    // which may interrupt or start over, so they come last.
    void show(const QString &text);
    void complete();
    void refuse(const QString &words = {});
    void stumble(const ServerError &error);
    // What was shown of this answer turns out to be the model thinking aloud.
    void retract();
    Entry &answer() { return m_answer; }
    // Another model goes on with the conversation. What only the one before could
    // read, such as its thoughts under seal, is to be taken out of each answer.
    void passOn(const std::function<void(Entry *answer)> &withoutSeals);
    // Something of the answer itself arrived, so asking again is no longer free.
    void begun() { m_begun = true; }
    // The answer stopped where its room ended. Whatever it asks to have done may
    // be half of what was meant, so none of it is.
    void cutShort() { m_cut = true; }
    bool wasCutShort() const { return m_cut; }
    // What the server says this answer took, added to those before it in the turn.
    void took(const Timing &timing);

    static ServerError errorIn(int status, const QJsonValue &body);
    static bool parseArguments(const QString &text, QJsonObject *arguments);
    static QString dataUri(const Picture &picture);
    static bool isLeftOut(const Picture &picture) { return picture.data.isEmpty(); }
    // The words of a result, with what the model should know about it.
    static QString resultText(const Call &call);
    static QString pictureNote(const QList<Picture> &pictures);

private:
    void request();
    void ask();
    void post(const QString &secret);
    void receive();
    void ended();
    void conclude();
    void proceed();
    void handOver();
    void finish();
    void fail(const Trouble &trouble);
    void handle(const Trouble &trouble);
    void letGo(bool abort);
    // About how many tokens the next request is, with room for its answer.
    qsizetype size() const;
    static qsizetype sizeOf(const Entry &entry);
    static qsizetype sizeOf(const Message &message);
    void trimPictures();
    // All but the newest screen. Says whether there was any other.
    bool leaveOutOldScreens();
    // Whether the next request, with a screen like the last one, is too long with all of these.
    bool isNearlyFull() const;
    static bool isTooLong(const ServerError &error);
    void trimTurns();
    void comeBack();
    static qsizetype listIn(const QString &text);
    static void leaveOutList(QString *text);
    static void leaveOut(Message *shown);
    Trouble networkTrouble() const;
    // How long the server asks to wait, or -1.
    int retryAfter() const;
    QString scrubbed(QString text) const;
    QString quoted(const QString &message) const;

    QNetworkAccessManager m_network;
    QUrl m_address;
    QString m_instructions;
    QJsonArray m_tools;
    QList<Entry> m_history;
    // Where in the history the turn began.
    qsizetype m_turnStart = 0;
    // The conversation, while there is a turn apart from it.
    struct Aside {
        QString instructions;
        QJsonArray tools;
        QList<Entry> history;
    };
    std::optional<Aside> m_aside;
    Timing m_timing;

    bool m_busy = false;
    // The model waits for the app, not the other way round.
    bool m_acting = false;
    // The model already got one unreadable call back.
    bool m_stumbled = false;
    QString m_shown;
    qsizetype m_shownBefore = 0;
    QStringList m_steered;

    QNetworkReply *m_reply = nullptr;
    // Which request this is, so a late token never starts an old one.
    int m_attempt = 0;
    bool m_retried = false, m_begun = false, m_complete = false, m_cut = false, m_down = false;
    EventStream m_stream;
    QByteArray m_errorBody;
    Entry m_answer;
    QString m_secret;
    int m_patience = 60000;
    QTimer m_silence;
    // The next step of the turn: at once, or after a wait before trying again.
    QTimer m_next;
    QElapsedTimer m_warm, m_said;

    // Once nothing has been asked for a moment.
    void readAheadSoon();
    void stopReadingAhead();
    QTimer m_idle;
    QPointer<QNetworkReply> m_ahead;
    // What it is reading that way, and what it has read to the end since the last request.
    QJsonObject m_reads, m_read;
    // The conversation isn't what the server remembers any more.
    bool m_shortened = false;
};
