#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>

#include "coordinates.h"
#include "localprofile.h"

// The AI behind Omargo. Every kind (a subscription's own program, a local
// server, a hosted API) sits behind this one shape, so the rest of the app
// never knows which it talks to. An engine keeps the conversation; it never
// touches the desktop itself.
//
// One turn: send() starts it, toolCall() asks the app to do something and
// answerTool() replies, as often as the model likes, and turnFinished() or
// failed() ends it. Engines are asynchronous and never block the GUI thread.
class Engine : public QObject {
    Q_OBJECT

public:
    struct Picture {
        QByteArray data;
        QString mimeType; // image/jpeg or image/png
    };
    struct Message {
        QString text;
        QList<Picture> pictures;
        // What the user said, as WAV files. Only for an AI that hears().
        QList<QByteArray> sounds = {};
        // Said into the room while it works, and maybe not meant for it at all. That is not
        // worth beginning an answer anew: it can wait for what the AI is told next.
        bool aside = false;
    };
    enum class Problem {
        NotSetUp, // The program or key is missing: the user has to do something in Settings.
        SignIn, // There, but not signed in, or the key is refused.
        Limit, // The plan's or key's allowance is used up, or too many requests.
        Unreachable, // Nothing answers: no network, or the local server is off.
        Unsupported, // The model takes no pictures or no tools.
        Refused, // The model or its provider declined the request.
        TooLong, // There is more in the conversation than the model can take.
        Failed, // Anything else.
    };
    Q_ENUM(Problem)
    // How this one is asked to work, for as long as it lives: see LocalProfile.
    // Without a word about it, as every AI of Omargo is.
    struct Manner {
        Units units = Units::Pixels;
        // Takes a plain request about one control by itself: see sendApart().
        bool compact = false;
        // May press at a place in the picture. Otherwise only the controls it
        // knows by number.
        bool points = true;
        // How many tokens fit, when that is known.
        int context = 0;
    };
    // What the answers of one turn took, when the server says so. Milliseconds
    // and tokens; -1 is not said.
    struct Timing {
        qint64 total = -1, load = -1, prompt = -1, output = -1;
        // Of what it read, some it still remembered from before.
        int promptTokens = -1, cachedTokens = -1, outputTokens = -1, requests = 0;
        // It was a turn outside the conversation, see sendApart().
        bool apart = false;
    };
    // Which model of a service answers, and how that is asked to.
    struct Choice {
        QString model;
        bool fast = false, hears = false;
        LocalProfile profile = {};
        bool points = true;
    };

    using QObject::QObject;

    // What the model is told, and the tools it may call: an array of
    // {"name", "description", "parameters": JSON schema}. Set before the first
    // send(); a change starts a new conversation.
    virtual void setUp(const QString &instructions, const QJsonArray &tools) = 0;

    // Gets everything slow out of the way (a process, a connection, a model
    // load) before there is a request. Calling it again costs nothing.
    virtual void warmUp() = 0;

    virtual void send(const Message &message) = 0;
    virtual void answerTool(const QString &callId, const Message &result, bool ok) = 0;
    // More from the user while a turn runs. An engine that can't pass it on at
    // once adds it to the next tool answer, or the next request.
    virtual void steer(const Message &message) = 0;
    // Ends the turn; nothing more is emitted for it, not even failed().
    virtual void interrupt() = 0;
    // The same when all was done already and only its last words are left, which nobody waits
    // for. Where the conversation is kept here it then says so, rather than that it was stopped
    // halfway: a small model would do it over.
    virtual void leaveAtDone(const QString &words) {
        Q_UNUSED(words)
        interrupt();
    }
    // Forgets the conversation, and keeps what warmUp() did.
    virtual void reset() = 0;
    virtual bool busy() const = 0;
    // How many milliseconds ago something was said or done in the conversation that it
    // remembers, or -1 when there is none.
    virtual qint64 idle() const { return -1; }
    // What failed last was up to the server, and not to what the model made of it.
    virtual bool brokeDown() const { return false; }

    // From the next request on another model of the same service answers, or the
    // same one at another speed, and the conversation goes on. Only for between
    // two turns. False when this engine can't do that, and there has to be another.
    virtual bool goOnWith(const Choice &next) {
        Q_UNUSED(next)
        return false;
    }

    virtual Manner manner() const { return {}; }
    // Whether it may press at a place in the picture from now on.
    virtual void setPointing(bool may) { Q_UNUSED(may) }
    virtual Timing timing() const { return {}; }
    // Like send(), but with instructions and tools for this one turn, and outside
    // the conversation: neither knows of the other. That goes on as it was once
    // this turn has ended, in whichever way.
    virtual void sendApart(const QString &instructions, const QJsonArray &tools, const Message &message) {
        Q_UNUSED(instructions)
        Q_UNUSED(tools)
        send(message);
    }
    // How many calls were in its last answer, also those it couldn't write right.
    virtual int proposed() const { return 0; }
    // Something the user asked and what came of it, for the conversation, when
    // this AI had no part in it there.
    virtual void remember(const QString &asked, const QString &outcome) {
        Q_UNUSED(asked)
        Q_UNUSED(outcome)
    }
    // Whether it understands speech by itself, which beats what a small program
    // on this PC makes of it.
    virtual bool hears() const { return false; }

signals:
    void toolCall(const QString &callId, const QString &name, const QJsonObject &arguments);
    // Everything that steer() added has reached the AI, so what it calls from here
    // on it wrote knowing that. An engine that can't tell doesn't say it.
    void caughtUp();
    // What send() was given goes to the AI now. Until then the program behind it was still
    // starting, which it has behind it when warmUp() came first. An engine that starts
    // nothing doesn't say it.
    void sentOff();
    // The answer as it is written, in pieces.
    void textDelta(const QString &text);
    void turnFinished(const QString &text);
    void failed(Engine::Problem problem, const QString &message);
    // How many tokens the AI read for an answer, how many of those it still remembered
    // from before, and how many it wrote. Only from one that is told.
    void tokensUsed(int input, int cached, int output);
};
