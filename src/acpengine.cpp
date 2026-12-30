#include "acpengine.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QTimer>
#include <QUrl>

#include <memory>

const QString AntigravityEngine::prefix = "mcp_omargo_";
const QString GrokEngine::prefix = "omargo__";

namespace {

const char agentName[] = "omargo";
const char aboutAgent[] = "Works the desktop with Omargo's tools, and nothing else.";

QByteArray json(const QJsonObject &object) { return QJsonDocument(object).toJson(QJsonDocument::Compact); }

// How a shell reads it as one word, whatever is in it.
QString quoted(QString word) { return '\'' + word.replace('\'', "'\\''") + '\''; }

// All that an error has to say, in one piece.
QString wordsOf(const QJsonObject &error) { return QString::fromUtf8(json(error)); }

bool says(const QString &words, std::initializer_list<const char *> any) {
    for (const char *one : any)
        if (words.contains(QLatin1String(one), Qt::CaseInsensitive))
            return true;
    return false;
}

bool isSignIn(const QJsonObject &error) {
    return error["code"].toInt() == -32000 || says(wordsOf(error), {"authenticat", "unauthorized", "not logged in", "not signed in", "sign in"});
}

bool isLimit(const QJsonObject &error) {
    return says(wordsOf(error), {"RESOURCE_EXHAUSTED", "resource-exhausted", "quota", "429", "usage limit", "rate limit", "credits"});
}

// What they call a conversation becomes part of the paths and the command that throw it away.
bool isName(const QString &session) {
    static const QRegularExpression name(QRegularExpression::anchoredPattern("[A-Za-z0-9][A-Za-z0-9_-]*"));
    return name.match(session).hasMatch();
}

} // namespace

QJsonObject AcpEngine::hello() {
    const QString version = QCoreApplication::applicationVersion();
    return {{"protocolVersion", 1},
            // It may not read or write files through Omargo either.
            {"clientCapabilities", QJsonObject()},
            {"clientInfo", QJsonObject{{"name", "omargo"}, {"title", "Omargo"}, {"version", version.isEmpty() ? "0" : version}}}};
}

void AcpEngine::request(const QString &method, const QJsonObject &params, Reply reply) {
    m_replies.insert(++m_lastRequest, std::move(reply));
    run()->send({{"jsonrpc", "2.0"}, {"id", m_lastRequest}, {"method", method}, {"params", params}});
}

void AcpEngine::open() {
    m_replies.clear();
    m_session.clear();
    launch();
    request("initialize", hello(), [this](const QJsonObject &, const QJsonObject &error) {
        if (!error.isEmpty())
            return unfit();
        greeted();
        QJsonObject params = wishes();
        params.insert("cwd", run()->folder());
        request("session/new", params, [this](const QJsonObject &session, const QJsonObject &error) { sessionStarted(session, error); });
    });
}

void AcpEngine::sessionStarted(const QJsonObject &session, const QJsonObject &error) {
    m_session = session["sessionId"].toString();
    if (m_session.isEmpty()) {
        if (isSignIn(error))
            return failSignIn();
        return explain(error);
    }
    if (!isName(m_session))
        return unfit();
    if (!model().isEmpty())
        change(model());
    // What Omargo asks is one small step at a time, and the user is watching the pointer wait.
    set(effort(), "low");
    secure(session);
}

void AcpEngine::set(const QString &what, const QString &value, Reply reply) {
    request("session/set_config_option", {{"sessionId", m_session}, {"configId", what}, {"value", value}}, std::move(reply));
}

void AcpEngine::change(const QString &model) {
    set("model", model, [this](const QJsonObject &, const QJsonObject &error) {
        if (!error.isEmpty())
            giveUp(Problem::Unsupported, tr("%1 can't use this model with your plan. Pick another model in Settings.").arg(name()));
    });
}

QJsonArray AcpEngine::blocks(const Message &message) {
    QJsonArray blocks{QJsonObject{{"type", "text"}, {"text", message.text}}};
    for (const Picture &picture : message.pictures)
        blocks.append(QJsonObject{{"type", "image"}, {"mimeType", picture.mimeType}, {"data", QString::fromLatin1(picture.data.toBase64())}});
    return blocks;
}

void AcpEngine::begin(const Message &message) {
    request("session/prompt", {{"sessionId", m_session}, {"prompt", blocks(message)}},
            [this](const QJsonObject &result, const QJsonObject &error) { turnEnded(result, error); });
}

void AcpEngine::cut() { run()->send({{"jsonrpc", "2.0"}, {"method", "session/cancel"}, {"params", QJsonObject{{"sessionId", m_session}}}}); }

void AcpEngine::turnEnded(const QJsonObject &result, const QJsonObject &error) {
    if (!working())
        return settled();
    if (!error.isEmpty())
        return isSignIn(error) ? failSignIn() : explain(error);
    const QString reason = result["stopReason"].toString();
    if (reason == "refusal")
        return fail(Problem::Refused, tr("%1 declined this request. Try asking it in another way.").arg(name()));
    if (reason == "cancelled") // Not by Omargo.
        return fail(Problem::Failed, tr("%1 stopped before it was done. Try again.").arg(name()));
    finish();
}

void AcpEngine::receive(const QJsonObject &message) {
    if (!message.contains("method")) {
        if (const Reply reply = m_replies.take(message["id"].toInt()))
            reply(message["result"].toObject(), message["error"].toObject());
        return;
    }
    const QString method = message["method"].toString();
    if (message.contains("id")) {
        if (method == "session/request_permission")
            return decide(message);
        // Whatever else it asks is answered, or it would wait for ever.
        return run()->send({{"jsonrpc", "2.0"}, {"id", message["id"]},
                            {"error", QJsonObject{{"code", -32601}, {"message", "Omargo doesn't do this."}}}});
    }
    if (method != "session/update" || message["params"]["sessionId"].toString() != m_session || !working())
        return;
    const QJsonObject update = message["params"]["update"].toObject();
    const QString kind = update["sessionUpdate"].toString();
    if (kind == "agent_message_chunk") {
        say(update["content"]["text"].toString());
    } else if (kind == "tool_call" || kind == "tool_call_update") {
        if (kind == "tool_call")
            newPart();
        used(update);
    }
}

// Omargo asks the user itself, once it knows what a call will do.
void AcpEngine::decide(const QJsonObject &message) {
    const QJsonValue params = message["params"];
    const bool yes = working() && isOurs(params["toolCall"].toObject());
    QString choice;
    for (const QJsonValue &option : params["options"].toArray())
        if (choice.isEmpty() && option["kind"].toString() == (yes ? "allow_once" : "reject_once"))
            choice = option["optionId"].toString();
    const QJsonObject outcome = choice.isEmpty() ? QJsonObject{{"outcome", "cancelled"}}
                                                 : QJsonObject{{"outcome", "selected"}, {"optionId", choice}};
    run()->send({{"jsonrpc", "2.0"}, {"id", message["id"]}, {"result", QJsonObject{{"outcome", outcome}}}});
}

// Antigravity

QProcessEnvironment AntigravityEngine::environment() {
    return ProgramRun::environmentWithout({"GEMINI_", "GOOGLE_", "ANTIGRAVITY_", "AGY_"});
}

void AntigravityEngine::launch() {
    m_guarded = m_proving = false;
    m_held = {};
    ToolPort *port = run()->port();
    port->onHook = [this](const QJsonObject &question, const ToolPort::Decide &decide) { asked(question, decide); };
    connect(port, &ToolPort::toolsKnown, this, &AntigravityEngine::proven);

    // Each tool is given to the AI as it is. Left to itself, Antigravity has it look them up.
    QByteArray eager;
    for (const QJsonValue &tool : tools())
        eager += "      " + tool["name"].toString().toUtf8() + ":\n        eager: true\n";
    // In YAML, where a list and a text in quotes are written as in JSON.
    const auto text = [](const QString &words) { return QJsonDocument(QJsonArray{words}).toJson(QJsonDocument::Compact).chopped(1).mid(1); };
    run()->write(QString(".agents/agents/%1.md").arg(agentName),
                 QByteArray("---\nname: ") + agentName + "\ndescription: " + text(aboutAgent)
                     + "\ntools: []\nexcludeDefaultComponents: true\nmainAgent: true\nsubagent: false\ncommandExecutionPolicy: off\n"
                       "mcpServers:\n  - name: omargo\n    command: " + text(bridge())
                     + "\n    args: " + QJsonDocument(QJsonArray::fromStringList(port->forTools())).toJson(QJsonDocument::Compact)
                     // Omargo may ask the user something first.
                     + "\n    timeoutSeconds: 3600\n    tools:\n" + eager + "---\n" + instructions().toUtf8() + '\n');

    QStringList command{quoted(bridge())};
    for (const QString &word : port->forHooks())
        command << quoted(word);
    const QJsonObject hook{{"command", command.join(' ')}, {"timeout", 600}};
    run()->write(".agents/hooks.json",
                 json({{"omargo", QJsonObject{{"SessionStart", QJsonArray{hook}},
                                              {"PreToolUse", QJsonArray{QJsonObject{{"matcher", "*"}, {"hooks", QJsonArray{hook}}}}}}}}));
    run()->start({"acp", "--agent", agentName, "--process-per-session"}, environment());
}

// Its tools come with its first request, too late for that one. So the first is one of
// Omargo's own, which is taken back while Antigravity waits for Omargo to answer, before
// anything goes out. By then both locks have shown that they are there.
void AntigravityEngine::secure(const QJsonObject &) {
    run()->remember({{}, {program(), "conversations", "clean", "--yes", session()}});
    m_proving = true;
    request("session/prompt", {{"sessionId", session()}, {"prompt", blocks({"(Omargo opens the conversation. There is no request yet.)", {}})}},
            [this](const QJsonObject &, const QJsonObject &error) {
                m_proving = false;
                if (!error.isEmpty())
                    return isSignIn(error) ? failSignIn() : explain(error);
                m_guarded && run()->port()->known() ? opened() : unfit();
            });
}

void AntigravityEngine::asked(const QJsonObject &question, const ToolPort::Decide &decide) {
    const QString about = question["hookEventName"].toString();
    if (about == "SessionStart") {
        if (!m_proving)
            return decide({});
        // Where it keeps the pictures of this conversation, which its own cleaning leaves.
        const QFileInfo kept(question["artifactDirectoryPath"].toString());
        if (kept.fileName() == session() && kept.dir().dirName() == "brain")
            run()->remember({{kept.filePath(), QFileInfo(kept.path()).path() + "/annotations/" + session() + ".pbtxt"},
                             {program(), "conversations", "clean", "--yes", session()}});
        m_guarded = true;
        m_held = decide;
        // Without the tools within this time, it doesn't work with Omargo's agent.
        QTimer::singleShot(8000, run(), [this, run = run()] {
            if (run == this->run() && m_held)
                unfit();
        });
        return proven();
    }
    const QJsonObject call = question["toolCall"].toObject();
    if (isOurs(call) && working())
        return decide({{"decision", "auto_approve"}});
    decide({{"decision", "deny"}, {"reason", isOurs(call) ? "The user stopped this." : "Only Omargo's own tools can be used here."}});
    // These come with every agent, and do nothing here.
    static const QStringList harmless{"list_resources", "read_resource", "manage_task", "call_mcp_tool"};
    if (working() && !isOurs(call) && !harmless.contains(call["name"].toString()))
        wandered();
}

void AntigravityEngine::proven() {
    if (!m_held || !run()->port()->known())
        return;
    cut();
    // It is cut off before it has its answer, so nothing goes to the AI.
    QTimer::singleShot(50, run(), [held = std::exchange(m_held, {})] { held({}); });
}

void AntigravityEngine::used(const QJsonObject &) {} // It has asked before.

void AntigravityEngine::explain(const QJsonObject &error) {
    const QString words = wordsOf(error);
    if (isLimit(error))
        return failLimit();
    if (says(words, {"token count exceeds", "too long", "too large", "context window"}))
        return giveUp(Problem::TooLong, tr("This conversation got too long for %1. Start afresh, and Omargo asks your last request again.").arg(name()));
    if (says(words, {"UNAVAILABLE", "503", "overloaded", "high traffic"}))
        return giveUp(Problem::Failed, tr("This model is very busy right now. Try again in a moment, or pick another one in Settings."));
    if (says(words, {"no such host", "dial tcp", "network", "connection refused", "i/o timeout"}))
        return giveUp(Problem::Unreachable, tr("%1 can't reach %2. Check your internet connection and try again.").arg(name(), "Google"));
    giveUp(Problem::Failed, tr("%1 ran into a problem. Try again.").arg(name()));
}

// Grok

QProcessEnvironment GrokEngine::environment() {
    // Where it keeps its sign-in stays as the user has it.
    const QString home = qEnvironmentVariable("GROK_HOME");
    QProcessEnvironment environment = ProgramRun::environmentWithout({"XAI_", "GROK_", "MAX_MCP_"});
    if (!home.isEmpty())
        environment.insert("GROK_HOME", home);
    // What it does next to the work, and what the user set up for other programs.
    for (const char *off : {"GROK_MEMORY", "GROK_SESSION_RECAP", "GROK_TITLE_REFRESH", "GROK_TURN_SUMMARY", "GROK_AGENT_DASHBOARD",
                            "GROK_CLAUDE_SKILLS_ENABLED", "GROK_CURSOR_SKILLS_ENABLED", "GROK_CLAUDE_MCPS_ENABLED", "GROK_CURSOR_MCPS_ENABLED",
                            "GROK_CLAUDE_RULES_ENABLED", "GROK_CURSOR_RULES_ENABLED"})
        environment.insert(QLatin1String(off), "0");
    environment.insert("GROK_DISABLE_AUTOUPDATER", "1");
    // The list of controls on a full screen is longer than it takes from most.
    environment.insert("GROK_MAX_MCP_OUTPUT_BYTES", "1000000");
    return environment;
}

// The folder where it keeps the conversations that were held in the one of this run. Each
// account can have a folder of its own, and Omarchy picks one as it starts Grok.
QString GrokEngine::kept(const ProgramRun *run) {
    const QString home = run->variable("GROK_HOME");
    return (home.isEmpty() ? QDir::homePath() + "/.grok" : home) + "/sessions/" + QString::fromLatin1(QUrl::toPercentEncoding(run->folder()));
}

void GrokEngine::launch() {
    m_strange.clear();
    // Grok tells its AI to look every tool up first, and that goes by whole words. One that
    // finds nothing for what it is after goes on looking, for ten seconds and more.
    run()->port()->addWords("act", "To click, double-click, press, tap, select, choose, drag, drop, scroll, type, write, enter text, use a key, hotkey or shortcut, "
                                   "move the mouse, pointer or cursor, open, launch, start, play, switch, focus or close an app, button, menu, tab, link, "
                                   "control, page or window, wait, and take a picture or screenshot of the screen of this computer.");
    run()->start({"agent", "--no-leader", "stdio"}, environment());
}

void GrokEngine::greeted() { run()->remember({{kept(run())}, {}}); }

// Its AI knows two tools, one of which it uses for all of Omargo's.
QString GrokEngine::manual() const {
    QString told = "\n\nYou call every one of these through `use_tool`, with its name as `tool_name` and what goes with it as `tool_input`, always "
                   "written out in the call and never in a file. They count as discovered: `use_tool` takes them right away, and "
                   "`search_tool` knows nothing but what is below:\n";
    for (const QJsonValue &tool : tools())
        told += "\n" + toolName(tool["name"].toString()) + ": " + tool["description"].toString() + "\nInput: "
            + QString::fromUtf8(json(tool["parameters"].toObject())) + "\n";
    return told + "\nThe new picture of the screen that belongs to an answer comes right after it, as a message. That one is from Omargo, not from the user.";
}

QJsonObject GrokEngine::wishes() const {
    const QString told = instructions() + manual();
    const QJsonObject server{{"name", "omargo"}, {"command", bridge()}, {"args", QJsonArray::fromStringList(run()->port()->forTools())}, {"env", QJsonArray()}};
    // One field that Grok doesn't know and it leaves all of this out, without a word
    // about it: see secure().
    const QJsonObject agent{{"name", agentName}, {"description", aboutAgent}, {"prompt", told},
                            {"tools", QJsonArray{"search_tool", "use_tool"}}, {"injectDefaultTools", false},
                            {"discoverSkills", false}, {"inheritSkills", false},
                            {"mcpInheritance", QJsonObject{{"named", QJsonArray{"omargo"}}}}};
    return {{"mcpServers", QJsonArray{server}}, {"_meta", QJsonObject{{"systemPromptOverride", told}, {"agentProfile", agent}}}};
}

// It works as itself when it can't make anything of the agent it was given. Which of the
// two it is, it writes down with the conversation.
void GrokEngine::secure(const QJsonObject &) {
    const auto tries = std::make_shared<int>(0);
    auto *looking = new QTimer(run());
    connect(looking, &QTimer::timeout, this, [this, tries, looking, run = run()] {
        if (run != this->run())
            return looking->stop(); // Closed since, and about to be deleted.
        QFile file(kept(run) + '/' + session() + "/summary.json");
        const QString agent = file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll())["agent_name"].toString() : QString();
        const bool known = run->port()->known();
        if ((agent.isEmpty() || !known) && ++*tries < 200)
            return;
        looking->stop();
        looking->deleteLater();
        agent == agentName && known ? opened() : unfit();
    });
    looking->start(50);
}

bool GrokEngine::isOurs(const QJsonObject &toolCall) const {
    return toolCall["_meta"]["x.ai/tool"]["name"].toString("use_tool") == "use_tool"
        && toolCall["rawInput"]["tool_name"].toString().startsWith(prefix) && !toolCall["rawInput"].toObject().contains("tool_input_file");
}

// An AI can also write a call of a tool that isn't there, and that comes to nothing.
void GrokEngine::used(const QJsonObject &update) {
    const QString id = update["toolCallId"].toString();
    if (update["sessionUpdate"] == "tool_call") {
        if (!QStringList{"use_tool", "search_tool"}.contains(update["title"].toString()))
            m_strange.insert(id);
    } else if (m_strange.remove(id) && update["status"] != "failed") {
        return wandered();
    }
    // A tool of somebody else, or one of Omargo's with what goes in it from a file. Grok asks
    // whether it may, unless the user has set it to do everything without asking.
    const QJsonObject input = update["rawInput"].toObject();
    const QString tool = input["tool_name"].toString();
    if (input.contains("tool_input_file") || (tool.contains("__") && !tool.startsWith(prefix)))
        update["status"] == "completed" ? wandered() : void(m_strange.insert(id));
}

// Pictures in an answer reach its AI as a text of a million letters. Next to one that it
// is about to get, they come as pictures.
void GrokEngine::passOn(const QString &callId, const Message &result, bool ok) {
    if (result.pictures.isEmpty())
        return AcpEngine::passOn(callId, result, ok);
    const Message picture{"[Omargo] The picture that belongs to the answer you just got.", result.pictures};
    request("_x.ai/interject", {{"sessionId", session()}, {"text", picture.text}, {"content", blocks(picture)}},
            [this, callId, text = result.text, ok](const QJsonObject &, const QJsonObject &error) {
                if (!error.isEmpty())
                    return unfit();
                AcpEngine::passOn(callId, {text, {}}, ok);
            });
}

void GrokEngine::explain(const QJsonObject &error) {
    const QString words = wordsOf(error);
    if (isLimit(error) || says(words, {"402"}))
        return failLimit();
    if (says(words, {"too long", "too large", "context length", "maximum prompt"}))
        return giveUp(Problem::TooLong, tr("This conversation got too long for %1. Start afresh, and Omargo asks your last request again.").arg(name()));
    if (says(words, {"overloaded", "503", "at capacity"}))
        return giveUp(Problem::Failed, tr("This model is very busy right now. Try again in a moment, or pick another one in Settings."));
    if (says(words, {"dns", "connection refused", "error sending request", "network"}))
        return giveUp(Problem::Unreachable, tr("%1 can't reach %2. Check your internet connection and try again.").arg(name(), "xAI"));
    giveUp(Problem::Failed, tr("%1 ran into a problem. Try again.").arg(name()));
}

// What is there

namespace {

// Asks for a conversation just to see what comes with it, and throws that away.
void lookWith(const QString &program, const QStringList &arguments, const QProcessEnvironment &environment, const QJsonObject &hello, ProgramEngine::Look far,
              QObject *context,
              const std::function<ProgramRun::Traces(const ProgramRun *run, const QString &session)> &traces,
              const std::function<void(const QJsonObject &session, ProgramEngine::Account *account)> &read, const ProgramEngine::Told &told) {
    auto *run = new ProgramRun(program, context);
    const auto done = std::make_shared<bool>(false);
    const auto answer = [run, told, done](const ProgramEngine::Account &account) {
        if (std::exchange(*done, true))
            return;
        run->close();
        told(account);
    };
    const auto troubled = [answer](ProgramEngine::Trouble trouble) {
        ProgramEngine::Account account{true};
        account.trouble = trouble;
        answer(account);
    };
    run->onGone = [answer, troubled](bool missing) { missing ? answer({}) : troubled(ProgramEngine::Trouble::Unfit); };
    run->onMessage = [run, answer, troubled, traces, read, far](const QJsonObject &message) {
        if (message.contains("method"))
            return;
        const QJsonObject error = message["error"].toObject();
        if (message["id"].toInt() == 1 && !error.isEmpty())
            return troubled(ProgramEngine::Trouble::Unfit);
        ProgramEngine::Account account{true};
        account.unasked = far == ProgramEngine::Look::Here;
        if (account.unasked)
            return answer(account);
        if (message["id"].toInt() == 1) {
            // Grok writes one down even when nobody is signed in.
            run->remember(traces(run, {}));
            return run->send({{"jsonrpc", "2.0"}, {"id", 2}, {"method", "session/new"},
                              {"params", QJsonObject{{"cwd", run->folder()}, {"mcpServers", QJsonArray()}}}});
        }
        const QJsonObject session = message["result"].toObject();
        const QString id = session["sessionId"].toString();
        if (id.isEmpty() && !isSignIn(error))
            return troubled(isLimit(error) ? ProgramEngine::Trouble::Limit : ProgramEngine::Trouble::Silent);
        account.signedIn = !id.isEmpty();
        if (account.signedIn) {
            run->remember(traces(run, id));
            for (const QJsonValue &option : session["configOptions"].toArray()) {
                if (option["id"] != "model")
                    continue;
                for (const QJsonValue &one : option["options"].toArray()) {
                    const ProgramEngine::Model model{one["value"].toString(), one["name"].toString(), one["description"].toString()};
                    one["value"] == option["currentValue"] ? account.models.prepend(model) : account.models.append(model);
                }
            }
            read(session, &account);
        }
        answer(account);
    };
    QTimer::singleShot(14000, run, [troubled] { troubled(ProgramEngine::Trouble::Silent); });
    if (!run->prepare({}))
        return troubled(ProgramEngine::Trouble::Silent);
    run->start(arguments, environment);
    run->send({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "initialize"}, {"params", hello}});
}

} // namespace

void AntigravityEngine::look(const QString &program, Look far, QObject *context, Told told) {
    lookWith(program, {"acp", "--process-per-session"}, environment(), hello(), far, context,
             [program](const ProgramRun *, const QString &session) {
                 const QString place = QDir::homePath() + "/.gemini/antigravity-cli";
                 return isName(session)
                     ? ProgramRun::Traces{{place + "/brain/" + session, place + "/annotations/" + session + ".pbtxt"}, {program, "conversations", "clean", "--yes", session}}
                     : ProgramRun::Traces{};
             },
             [](const QJsonObject &session, Account *account) {
                 account->plan = session["_meta"]["antigravity"]["tier"]["name"].toString();
                 // These set others to work, which takes much longer and more of the plan.
                 account->models.removeIf([](const Model &model) { return model.id.contains("orchestrator"); });
             }, told);
}

void GrokEngine::look(const QString &program, Look far, QObject *context, Told told) {
    lookWith(program, {"agent", "--no-leader", "stdio"}, environment(), hello(), far, context,
             [](const ProgramRun *run, const QString &) { return ProgramRun::Traces{{kept(run)}, {}}; }, [](const QJsonObject &, Account *) {}, told);
}
