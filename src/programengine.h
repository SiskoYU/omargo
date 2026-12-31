#pragma once

#include <QPointer>
#include <QTimer>

#include <optional>

#include "engine.h"
#include "programrun.h"

// What the engines have in common that use a program of somebody else, which is
// signed in with the user's own subscription: Claude Code, Antigravity and Grok.
//
// Such a program can do a lot by itself: run commands, change files, search the
// web, use whatever the user connected to it. None of that passes Omargo's gate.
// So each conversation is opened with Omargo's tools and nothing else, that has to
// show before anything of the user goes in, and one that does something else all
// the same is stopped.
//
// Each conversation has a run of the program of its own.
class ProgramEngine : public Engine {
    Q_OBJECT

public:
    struct Options {
        QString program;
        QString model; // Empty for the one chosen in the program itself.
        // Omargo's own program, which gives the tools. Empty for the one that runs.
        QString bridge = {};
        // Milliseconds in which it has to be ready for a request.
        int opensWithin = 30000;
        // The same for an answer to a question of Omargo's own while it works on one:
        // the AI may take long, but the program itself doesn't.
        int answersWithin = 30000;
    };
    struct Model {
        QString id;
        QString name;
        QString note;
    };
    enum class Trouble {
        None,
        Silent, // Its maker can't be reached, or it takes too long.
        Limit, // The plan is used up.
        Unfit, // This version doesn't work the way Omargo uses it.
    };
    // What there is of the program on this PC, and what it can be used with.
    struct Account {
        bool installed = false, signedIn = false;
        // Nobody asked whether it is signed in: see Look.
        bool unasked = false;
        QString plan = {}; // As its maker names it, or empty.
        QList<Model> models = {}; // The one chosen in the program itself first.
        // Why it didn't come to saying who is signed in, when that isn't because nobody is.
        Trouble trouble = Trouble::None;
    };
    using Told = std::function<void(const Account &account)>;
    // How far to look. Some have to ask their maker who is signed in, and open a
    // conversation for it, which is more than a list of what there is should do.
    enum class Look { Here, Account };

    void setUp(const QString &instructions, const QJsonArray &tools) override;
    void warmUp() override;
    void send(const Message &message) override;
    void answerTool(const QString &callId, const Message &result, bool ok) override;
    void steer(const Message &message) override;
    void interrupt() override;
    void reset() override;
    bool busy() const override { return m_busy; }
    bool goOnWith(const Choice &next) override;

signals:
    // A conversation is open: the next request goes out at once.
    void ready();

protected:
    ProgramEngine(const Options &options, QObject *parent);

    // What to call it, and what the user types in a terminal to sign in.
    virtual QString name() const = 0;
    virtual QString signsInWith() const = 0;
    // How its AI knows one of Omargo's tools.
    virtual QString toolName(const QString &tool) const = 0;

    // Starts the program and gets a conversation going. Says opened() once that is
    // there and it is certain that it can use Omargo's tools and nothing else.
    virtual void open() = 0;
    virtual void receive(const QJsonObject &message) = 0;
    // Hands a request over. finish() or fail() ends it.
    virtual void begin(const Message &message) = 0;
    // Has it stop what it is working on, and says settled() once it has.
    virtual void cut() = 0;
    virtual void change(const QString &model) = 0;
    // The answer of a tool, on its way to the AI.
    virtual void passOn(const QString &callId, const Message &result, bool ok);
    // Asks the program anything that it answers at once, also when it is at work.
    virtual void poke() = 0;
    // When it is about to be gone, for good.
    virtual void closing() {}
    // Whether it has shown, for this request too, that it has Omargo's tools and nothing else.
    virtual bool sure() const { return true; }

    ProgramRun *run() const { return m_run; }
    const QString &program() const { return m_options.program; }
    const QString &model() const { return m_options.model; }
    // Omargo's instructions, with how the tools are called here.
    QString instructions() const;
    const QJsonArray &tools() const { return m_tools; }
    QString bridge() const;
    static QString userMark();
    // There is a request in the program's hands, and its answers still count.
    bool working() const { return m_busy && !m_waiting && !m_settling; }

    void opened();
    // It doesn't confirm that Omargo's tools are all that it can use.
    void unfit();
    void settled();
    // A piece of the answer. With newPart() what follows is said apart from it: a
    // model can say something, call a tool, and say something else.
    void say(const QString &text);
    void newPart() { m_newPart = true; }
    bool saidSomething() const { return !m_newPart && !m_answer.isEmpty(); }
    void finish();
    // It did something with other tools than Omargo's.
    void wandered();
    void fail(Problem problem, const QString &message);
    // The same, and the next request starts afresh.
    void giveUp(Problem problem, const QString &message) {
        closeRun();
        fail(problem, message);
    }
    void failSignIn();
    void failLimit(const QDateTime &until = {});

    void closeRun();

private:
    void startRun();
    void renew();
    void startTurn();
    void gone(bool missing);
    void lookAfter();
    void called(const QString &callId, const QString &name, const QJsonObject &arguments);
    void take(const QString &callId, const QString &name, const QJsonObject &arguments);
    void endTurn();
    void forgetTurn();

    Options m_options;
    QString m_instructions;
    QJsonArray m_tools;
    bool m_isSetUp = false, m_wanted = false;

    ProgramRun *m_run = nullptr;
    bool m_open = false, m_used = false;
    bool m_restarted = false; // Once, until a turn works again.
    QTimer m_patience; // Until it is ready for a request.
    QTimer m_watch; // While it works on one.
    bool m_silent = false; // Since it was asked something the last time.

    bool m_busy = false;
    std::optional<Message> m_waiting; // Not handed over yet.
    bool m_settling = false; // The turn that was cut off is still ending.
    QTimer m_settles;
    QTimer m_calms; // From its end until the last of its calls must have come in.
    bool m_cutOff = false; // The AI doesn't know yet that its last turn was.
    QList<Message> m_later; // What the user added and the AI didn't get yet.
    QString m_answer;
    bool m_wrote = false, m_newPart = false;
};
