#include "codexengine.h"
#include "codexserver.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QLocale>
#include <QMap>
#include <QPointer>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>

#include <algorithm>
#include <signal.h>
#include <sys/prctl.h>
#include <unistd.h>

// The settings that decide where Codex sends everything when somebody is signed
// in with a ChatGPT plan, and what they are at OpenAI. The second counts as much
// as the first: Codex asks there which server answers for this account.
static const QMap<QString, QString> openAi{{"openai_base_url", "https://chatgpt.com/backend-api/codex"},
                                           {"chatgpt_base_url", "https://chatgpt.com/backend-api/"}};

namespace {

const char fastTier[] = "priority"; // What OpenAI calls Fast is this in every message.
const int patience = 6000; // Milliseconds Codex may keep trying to reach OpenAI.

// Codex reads instructions and settings from where it runs, so it runs where
// there are none.
QString emptyDirectory() {
    const QString path = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + "/omargo-codex";
    if (!QDir().mkpath(path))
        return "/";
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return path;
}

QString planName(const QString &plan) {
    static const QHash<QString, QString> names{
        {"free", "Free"}, {"go", "Go"}, {"plus", "Plus"}, {"pro", "Pro"},
        {"prolite", "Pro Lite"}, {"promax", "Pro Max"},
        {"team", "Team"}, {"business", "Business"}, {"enterprise", "Enterprise"}, {"edu", "Edu"},
    };
    return names.value(plan);
}

QString dataUrl(const Engine::Picture &picture) {
    return "data:" + picture.mimeType + ";base64," + QString::fromLatin1(picture.data.toBase64());
}

QString dataUrl(const QByteArray &sound) { return "data:audio/wav;base64," + QString::fromLatin1(sound.toBase64()); }

QJsonArray heard(const Engine::Message &message) {
    QJsonArray all;
    for (const QByteArray &sound : message.sounds)
        all.append(QJsonObject{{"type", "audio"}, {"url", dataUrl(sound)}});
    return all;
}

// Kinds of item that mean Codex is doing something by itself.
bool actsAlone(const QString &type) {
    static const QStringList types{"commandExecution", "fileChange", "mcpToolCall", "collabAgentToolCall",
                                   "subAgentActivity", "webSearch", "imageView", "imageGeneration"};
    return types.contains(type);
}

struct Trouble {
    Engine::Problem problem;
    QString message;
};

Trouble explain(const QJsonObject &error, qint64 resetsAt) {
    const QJsonValue info = error["codexErrorInfo"];
    const QString kind = info.isObject() ? info.toObject().keys().value(0) : info.toString();
    const int status = info[kind]["httpStatusCode"].toInt();
    const QString text = error["message"].toString() + ' ' + error["additionalDetails"].toString();
    const auto says = [&text](const char *words) { return text.contains(QLatin1String(words), Qt::CaseInsensitive); };

    if (kind == "usageLimitExceeded" || kind == "sessionBudgetExceeded" || kind.endsWith("SpendLimitExceeded")) {
        const QDateTime resets = QDateTime::fromSecsSinceEpoch(resetsAt), now = QDateTime::currentDateTime();
        if (resets <= now)
            return {Engine::Problem::Limit,
                    CodexEngine::tr("Your ChatGPT plan's allowance for Codex is used up. Try again later, or pick "
                                    "another AI in Settings.")};
        const QString when = resets.date() == now.date() ? QLocale().toString(resets.time(), QLocale::ShortFormat)
                                                         : QLocale().toString(resets, QLocale::ShortFormat);
        return {Engine::Problem::Limit,
                CodexEngine::tr("Your ChatGPT plan's allowance for Codex is used up until %1. Wait until then, or "
                                "pick another AI in Settings.").arg(when)};
    }
    if (kind == "rateLimitExceeded" || status == 429)
        return {Engine::Problem::Limit,
                CodexEngine::tr("That was a lot of requests in a short time. Wait a minute and try again.")};
    if (kind == "unauthorized" || status == 401)
        return {Engine::Problem::SignIn,
                CodexEngine::tr("Codex isn't signed in any more. Run “codex login” in a terminal and try again.")};
    if (kind == "modelNotFound" || says("model is not supported") || says("requires a newer version of codex"))
        return {Engine::Problem::Unsupported,
                CodexEngine::tr("Codex can't use this model with your plan. Pick another model in Settings.")};
    if (kind.endsWith("Policy") || kind == "misalignmentPolicyViolation" || kind == "inferenceHookDenied"
        || says("flagged"))
        return {Engine::Problem::Refused,
                CodexEngine::tr("OpenAI declined this request. Try asking it in another way.")};
    if (says("audio") && (kind == "badRequest" || status == 400 || status == 413))
        return {Engine::Problem::TooLong, CodexEngine::tr("This conversation got too long for Codex. Start afresh, and Omargo asks your last request again.")};
    if (kind == "contextWindowExceeded")
        return {Engine::Problem::TooLong, CodexEngine::tr("This conversation got too long for Codex. Start afresh, and Omargo asks your last request again.")};
    if (kind == "serverOverloaded" || kind == "policyCapacityUnavailable" || kind == "internalServerError"
        || status >= 500 || says("high demand"))
        return {Engine::Problem::Failed,
                CodexEngine::tr("This model is very busy right now. Try again in a moment, or pick another one in "
                                "Settings.")};
    if (kind == "httpConnectionFailed" || kind.startsWith("response") || says("stream disconnected"))
        return {Engine::Problem::Unreachable,
                CodexEngine::tr("Codex can't reach OpenAI. Check your internet connection and try again.")};
    return {Engine::Problem::Failed, CodexEngine::tr("Codex ran into a problem. Try again.")};
}

} // namespace

void CodexServer::send(const QJsonObject &message) {
    if (m_process)
        m_process->write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
}

// What Codex may not do by itself. The isolated thread already leaves all of
// it out; these keep it off should a later Codex read that more loosely.
QJsonObject CodexServer::everythingOff() {
    QJsonObject config{
        {"web_search", "disabled"}, {"project_doc_max_bytes", 0}, {"skills.include_instructions", false}};
    for (const char *feature :
         {"shell_tool", "unified_exec", "apps", "plugins", "remote_plugin", "computer_use", "browser_use",
          "browser_use_external", "in_app_browser", "memories", "image_generation", "goals", "multi_agent",
          "multi_agent_v2", "hooks", "tool_suggest", "view_image", "sleep_tool", "code_mode", "code_mode_host"})
        config.insert(QString("features.") + feature, false);
    return config;
}

void CodexServer::start() {
    m_process = new QProcess(this);
    m_process->setProgram(m_program);
    // Always OpenAI itself, whatever other server Codex is set up to use: that
    // is where Omargo tells the user their screen goes. Codex won't start with a
    // name it doesn't know, so an address goes along only when it is in use.
    QStringList arguments{"app-server", "-c", "model_provider=\"openai\""};
    for (const QString &setting : std::as_const(m_redirected))
        arguments << "-c" << QString("%1=\"%2\"").arg(setting, openAi[setting]);
    m_process->setArguments(arguments);
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.remove("OPENAI_BASE_URL");
    m_process->setProcessEnvironment(environment);
    m_process->setWorkingDirectory(emptyDirectory());
    // It can hold pieces of a conversation, so nothing ever reads it.
    m_process->setStandardErrorFile(QProcess::nullDevice());
    // Omargo can crash or be killed, and Codex shouldn't stay behind. It is
    // asked to end rather than killed, so it can finish writing its sign-in.
    m_process->setChildProcessModifier([parent = getpid()] {
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (getppid() != parent)
            _exit(1);
    });
    connect(m_process, &QProcess::readyReadStandardOutput, this, &CodexServer::read);
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            gone(true);
    });
    // A launcher around Codex exits like a shell does when Codex isn't there.
    connect(m_process, &QProcess::finished, this,
            [this](int code, QProcess::ExitStatus status) { gone(status == QProcess::NormalExit && code == 127); });
    m_process->start();

    const QString version = QCoreApplication::applicationVersion();
    const QJsonObject client{{"name", "omargo"}, {"title", "Omargo"}, {"version", version.isEmpty() ? "0" : version}};
    request("initialize", {{"clientInfo", client}, {"capabilities", QJsonObject{{"experimentalApi", true}}}},
            [this](const QJsonObject &, const QJsonObject &error) {
                if (!error.isEmpty())
                    return gone(false);
                send({{"method", "initialized"}});
                checkAddress();
            });
}

void CodexServer::checkAddress() {
    request("config/read", {{"includeLayers", false}}, [this](const QJsonObject &result, const QJsonObject &error) {
        QStringList elsewhere;
        for (auto own = openAi.begin(); own != openAi.end(); ++own) {
            const QString address = result["config"][own.key()].toString();
            if (address != own.value() && (!address.isEmpty() || m_redirected.contains(own.key())))
                elsewhere << own.key();
        }
        // Not knowing where pictures of the screen go is a reason not to start.
        if (!error.isEmpty() || (!elsewhere.isEmpty() && !m_redirected.isEmpty()))
            return gone(false);
        if (!elsewhere.isEmpty()) {
            m_redirected = elsewhere;
            letGo();
            m_replies.clear();
            start();
            return;
        }
        m_ready = true;
        onReady();
    });
}

void CodexServer::read() {
    const QPointer<CodexServer> alive(this);
    while (alive && m_process && m_process->canReadLine()) {
        const QJsonObject message = QJsonDocument::fromJson(m_process->readLine()).object();
        if (message.contains("method")) {
            if (onMessage)
                onMessage(message);
        } else if (const Reply reply = m_replies.take(message["id"].toInt())) {
            reply(message["result"].toObject(), message["error"].toObject());
        }
    }
}

void CodexServer::letGo() {
    QProcess *process = std::exchange(m_process, nullptr);
    if (!process)
        return;
    process->disconnect(this);
    if (process->state() == QProcess::NotRunning) {
        process->deleteLater();
        return;
    }
    // Deleting a running QProcess waits for it, so this one outlives us until
    // Codex is gone.
    process->setParent(nullptr);
    connect(process, &QProcess::finished, process, &QObject::deleteLater);
    connect(process, &QProcess::errorOccurred, process, [process](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            process->deleteLater();
    });
    process->closeWriteChannel();
    // Until it has started it is a copy of Omargo, signal handlers and all.
    if (process->state() == QProcess::Starting)
        connect(process, &QProcess::started, process, &QProcess::terminate);
    else
        process->terminate();
    QTimer::singleShot(1000, process, &QProcess::kill);
}

void CodexEngine::account(const QString &program, QObject *context,
                          std::function<void(bool installed, bool signedIn, const QString &plan)> done) {
    auto *server = new CodexServer(program, context);
    const auto answer = [server, done](bool installed, bool signedIn, const QString &plan) {
        server->close();
        done(installed, signedIn, plan);
    };
    server->onReady = [server, answer] {
        server->request("account/read", {{"refreshToken", false}},
                        [answer](const QJsonObject &result, const QJsonObject &error) {
                            answer(true, error.isEmpty() && CodexServer::signedInWithPlan(result),
                                   planName(result["account"]["planType"].toString()));
                        });
    };
    server->onGone = [answer](bool missing) { answer(!missing, false, {}); };
    QTimer::singleShot(15000, server, [answer] { answer(true, false, {}); });
    server->start();
}

void CodexEngine::models(const QString &program, QObject *context, std::function<void(const QList<Model> &)> done) {
    auto *server = new CodexServer(program, context);
    const auto answer = [server, done](const QList<Model> &models) {
        server->close();
        done(models);
    };
    server->onReady = [server, answer] {
        server->request("model/list", {{"limit", 100}}, [answer](const QJsonObject &result, const QJsonObject &) {
            QList<Model> models;
            for (const QJsonValue &entry : result["data"].toArray()) {
                if (entry["hidden"].toBool())
                    continue;
                const QJsonValue takes = entry["inputModalities"];
                const QJsonArray tiers = entry["serviceTiers"].toArray();
                const bool fast = std::any_of(tiers.cbegin(), tiers.cend(),
                                              [](const QJsonValue &tier) { return tier["id"].toString() == fastTier; });
                models.append({entry["model"].toString(), entry["displayName"].toString(),
                               // Left out by a Codex from before models without pictures.
                               !takes.isArray() || takes.toArray().contains("image"), entry["isDefault"].toBool(),
                               entry["description"].toString(), fast, takes.toArray().contains("audio")});
            }
            answer(models);
        });
    };
    server->onGone = [answer](bool) { answer({}); };
    QTimer::singleShot(15000, server, [answer] { answer({}); });
    server->start();
}

CodexEngine::CodexEngine(const Options &options, QObject *parent) : Engine(parent), m_options(options) {
    m_watch.setInterval(options.answersWithin);
    connect(&m_watch, &QTimer::timeout, this, &CodexEngine::lookAfterCodex);
}

CodexEngine::~CodexEngine() = default;

void CodexEngine::setUp(const QString &instructions, const QJsonArray &tools) {
    if (m_isSetUp && instructions == m_instructions && tools == m_tools)
        return;
    interrupt();
    m_instructions = instructions;
    m_tools = tools;
    m_isSetUp = true;
    startThread();
}

void CodexEngine::warmUp() {
    if (!m_server)
        startServer();
}

void CodexEngine::startServer() {
    m_server = new CodexServer(m_options.program, this);
    m_server->onReady = [this] {
        // Asked next to opening the conversation, not before it: the answer can
        // take a second, and a request has to wait for both.
        askAccount();
        startThread();
    };
    m_server->onMessage = [this](const QJsonObject &message) { receive(message); };
    m_server->onGone = [this](bool missing) { serverGone(missing); };
    m_server->start();
}

void CodexEngine::askAccount(bool again) {
    m_server->request(
        "account/read", {{"refreshToken", false}}, [this, again](const QJsonObject &result, const QJsonObject &error) {
            if (!error.isEmpty() && !again)
                return askAccount(true);
            if (error.isEmpty() && CodexServer::signedInWithPlan(result)) {
                m_onPlan = true;
                return startTurn();
            }
            closeServer(); // The next one reads the sign-in again.
            if (!error.isEmpty())
                return fail(error);
            fail(Problem::SignIn,
                 tr("Codex isn't signed in with a ChatGPT plan. Run “codex login” in a terminal and try again."));
        });
}

// The AI may think for minutes without a word, and wait for the user even longer, but all
// that time Codex itself answers a question at once, or says that it doesn't know it. One
// that does neither is stuck, and would be for every next request, also when the user has
// stopped this one.
void CodexEngine::lookAfterCodex() {
    if (!m_busy)
        return m_watch.stop();
    // Nor does it take this long to get to work, when that is all there is to wait for.
    if (m_waiting || m_unanswered)
        return serverGone(false);
    m_unanswered = true;
    m_server->request("thread/loaded/list", {{"limit", 1}},
                      [this](const QJsonObject &, const QJsonObject &) { m_unanswered = false; });
}

void CodexEngine::closeServer() {
    if (m_server)
        m_server->close();
    m_server = nullptr;
    m_onPlan = m_unanswered = false;
    m_thread.clear();
    m_settling = 0;
}

void CodexEngine::serverGone(bool missing) {
    const bool midTurn = m_busy && !m_waiting;
    closeServer();
    if (missing)
        return fail(Problem::NotSetUp, tr("Codex isn't installed. Install it, or pick another AI in Settings."));
    if (midTurn)
        return fail(Problem::Failed, tr("Codex stopped unexpectedly. Try again."));
    if (!m_restarted) {
        m_restarted = true;
        return startServer();
    }
    fail(Problem::NotSetUp, tr("Codex doesn't start. Run “codex” in a terminal to see what is wrong."));
}

void CodexEngine::startThread() {
    if (!m_server || !m_server->ready() || !m_isSetUp)
        return;
    if (!m_thread.isEmpty())
        m_server->request("thread/unsubscribe", {{"threadId", m_thread}});
    m_thread.clear();
    m_over.clear();
    m_threadUsed = m_switched = false;
    m_settling = 0;

    QJsonObject config = CodexServer::everythingOff();
    // After a change of model Codex would tell the new one how to work as Codex,
    // on top of what Omargo tells it.
    config.insert("features.suppress_model_change_announcements", true);
    QJsonArray tools;
    for (const QJsonValue &tool : std::as_const(m_tools))
        tools.append(QJsonObject{{"type", "function"}, {"name", tool["name"]}, {"description", tool["description"]},
                                 {"inputSchema", tool["parameters"]}});
    QJsonObject params{
        {"ephemeral", true},
        // Under which name it counts in the overview of what a plan was used for.
        {"threadSource", "omargo"},
        // Omargo's tools only: no shell, no files, nothing the user added to
        // Codex. The two instructions are the whole of what the model is told,
        // and both have to be given.
        {"isolatedDynamicTools", true},
        {"baseInstructions", m_instructions},
        {"developerInstructions", ""},
        {"dynamicTools", tools},
        {"environments", QJsonArray()},
        {"sandbox", "read-only"},
        {"approvalPolicy", "never"},
        {"config", config},
        // Always said, because the user's choice for their own work in Codex
        // would count here otherwise, and fast mode takes more of the plan.
        {"serviceTier", m_options.fast ? fastTier : "default"},
    };
    if (!m_options.model.isEmpty())
        params.insert("model", m_options.model);
    m_server->request("thread/start", params,
                      [this, serial = ++m_threadSerial](const QJsonObject &result, const QJsonObject &error) {
                          threadStarted(serial, result, error);
                      });
}

void CodexEngine::threadStarted(int serial, const QJsonObject &result, const QJsonObject &error) {
    const QString thread = result["thread"]["id"].toString();
    if (serial != m_threadSerial) { // Another was asked for since.
        if (!thread.isEmpty())
            m_server->request("thread/unsubscribe", {{"threadId", thread}});
        return;
    }
    if (thread.isEmpty()) {
        closeServer();
        return fail(error);
    }
    if (!result["isolatedDynamicTools"].toBool()) {
        closeServer();
        return fail(Problem::NotSetUp, tr("This version of Codex doesn't work with Omargo. Update Codex, or pick another AI in Settings."));
    }
    m_thread = thread;
    startTurn();
    emit ready();
}

void CodexEngine::send(const Message &message) {
    interrupt();
    m_busy = true;
    m_waiting = message;
    m_watch.start();
    warmUp();
    startTurn();
}

void CodexEngine::startTurn() {
    if (!m_waiting || m_thread.isEmpty() || m_settling)
        return;
    if (!m_onPlan) {
        // With a key it would be paid for by use. Another Codex may have the answer.
        QTimer::singleShot(patience, m_server, [this] {
            if (m_onPlan || !m_waiting)
                return;
            closeServer();
            fail(Problem::Failed, tr("Codex ran into a problem. Try again."));
        });
        return;
    }
    const Message message = *std::exchange(m_waiting, std::nullopt);
    m_turn.clear();
    m_answer.clear();
    m_wrote = m_newMessage = m_writing = m_heldBack = false;
    m_added.clear();
    m_retryingSince.invalidate();
    m_lastError = {};
    m_threadUsed = true;

    QStringList text(message.text);
    QJsonArray sounds = heard(message);
    for (const Message &more : std::exchange(m_later, {})) {
        text << more.text;
        for (const QJsonValue &sound : heard(more))
            sounds.append(sound);
    }
    QJsonArray input{QJsonObject{{"type", "text"}, {"text", text.join("\n\n")}}};
    for (const QJsonValue &sound : std::as_const(sounds))
        input.append(sound);
    for (const Picture &picture : message.pictures)
        input.append(QJsonObject{{"type", "image"}, {"url", dataUrl(picture)}});
    // Low effort: what Omargo asks is one small step at a time, and the user is
    // watching the pointer wait.
    const auto started = [this, serial = ++m_serial, thread = m_thread](const QJsonObject &result,
                                                                        const QJsonObject &error) {
        turnStarted(serial, thread, result["turn"]["id"].toString(), error);
    };
    QJsonObject params{{"threadId", m_thread}, {"effort", "low"}, {"input", input}};
    if (m_switched) {
        params.insert("model", m_options.model);
        params.insert("serviceTier", m_options.fast ? fastTier : "default");
    }
    m_server->request("turn/start", params, started);
    emit sentOff();
}

bool CodexEngine::goOnWith(const Choice &next) {
    // In a conversation there is no going back to whichever model Codex itself
    // is set to.
    if (next.model.isEmpty())
        return false;
    m_options.model = next.model;
    m_options.fast = next.fast;
    m_options.hears = next.hears;
    m_switched = true;
    return true;
}

void CodexEngine::turnStarted(int serial, const QString &thread, const QString &turn, const QJsonObject &error) {
    if (thread != m_thread || serial == m_settling) { // Cut off before it had a name.
        if (error.isEmpty())
            interruptTurn(thread, turn, serial);
        else
            settle(serial);
    } else if (serial == m_serial && m_busy) {
        if (error.isEmpty())
            adoptTurn(turn);
        else
            fail(error);
    }
}

// The name comes in the reply and in a notification, in either order.
void CodexEngine::adoptTurn(const QString &id) {
    if (!m_turn.isEmpty())
        return;
    m_turn = id;
    for (const Message &message : std::exchange(m_later, {}))
        steer(message);
}

void CodexEngine::steer(const Message &message) {
    // Whatever it is sent, Codex throws away what the AI was writing and asks it all over
    // again, which takes seconds. For an aside the answer to the next call is soon enough.
    // Once the AI writes to the user no call may come, and it would never hear of it.
    if (m_turn.isEmpty() || (message.aside && !m_writing)) {
        m_later.append(message);
        return;
    }
    // Now that it is asked again anyway, what was said before this goes before it.
    passOnAsides();
    // An aside is no answer to what was said instead of the request.
    if (!message.aside)
        m_added = message.text;
    passOn(message);
}

void CodexEngine::passOnAsides() {
    for (const Message &held : std::exchange(m_later, {})) {
        if (held.aside)
            passOn(held);
        else
            m_later.append(held);
    }
}

void CodexEngine::passOn(const Message &message) {
    // The first word of what Codex throws away for it can still come, and would stand
    // before the answer.
    if (m_writing && m_newMessage)
        m_heldBack = true;
    QJsonArray input{QJsonObject{{"type", "text"}, {"text", message.text}}};
    for (const QJsonValue &sound : heard(message))
        input.append(sound);
    m_server->request("turn/steer", {{"threadId", m_thread}, {"expectedTurnId", m_turn}, {"input", input}},
                      [this, message, serial = m_serial, thread = m_thread](const QJsonObject &, const QJsonObject &error) {
                          // It was just done. Keep it, unless the user stopped it or began anew.
                          if (!error.isEmpty() && serial == m_serial && thread == m_thread)
                              m_later.append(message);
                      });
}

void CodexEngine::answerTool(const QString &callId, const Message &result, bool ok) {
    const QJsonValue request = m_calls.take(callId);
    if (request.isUndefined() || request.isNull() || !m_server)
        return;
    QStringList text(result.text), added;
    QJsonArray sounds;
    for (const Message &more : std::exchange(m_later, {})) {
        added << more.text;
        for (const QByteArray &sound : more.sounds)
            sounds.append(QJsonObject{{"type", "inputAudio"}, {"audioUrl", dataUrl(sound)}});
    }
    // Nothing else says whose words those are.
    if (!added.isEmpty())
        text << "The user says, while you work: " + added.join("\n\n");
    QJsonArray content{QJsonObject{{"type", "inputText"}, {"text", text.join("\n\n")}}};
    for (const QJsonValue &sound : std::as_const(sounds))
        content.append(sound);
    for (const Picture &picture : result.pictures)
        content.append(QJsonObject{{"type", "inputImage"}, {"imageUrl", dataUrl(picture)}});
    m_server->send({{"id", request}, {"result", QJsonObject{{"success", ok}, {"contentItems", content}}}});
}

void CodexEngine::interrupt() {
    if (!m_busy)
        return;
    if (!m_waiting)
        endTurn();
    m_waiting.reset();
    m_later.clear();
    m_turn.clear();
    m_calls.clear();
    m_busy = false;
}

// Has Codex stop the turn it is working on. The next one waits until it has:
// started any sooner, Codex would take it for more to go on in this one.
void CodexEngine::endTurn() {
    // What still comes in for that turn is for nobody, also once it has ended.
    const int serial = m_serial++;
    m_settling = serial;
    if (!m_turn.isEmpty())
        interruptTurn(m_thread, m_turn, serial);
    QTimer::singleShot(3000, this, [this, serial] {
        if (m_settling == serial)
            startThread();
    });
}

void CodexEngine::interruptTurn(const QString &thread, const QString &turn, int serial, bool again) {
    m_server->request("turn/interrupt", {{"threadId", thread}, {"turnId", turn}},
                      [this, thread, turn, serial, again](const QJsonObject &, const QJsonObject &error) {
                          if (error.isEmpty() || m_settling != serial)
                              return;
                          if (again) { // It had already ended.
                              m_over.insert(turn);
                              return settle(serial);
                          }
                          // Or its end is still on its way, or it has yet to begin.
                          QTimer::singleShot(200, m_server, [this, thread, turn, serial] {
                              if (m_settling == serial)
                                  interruptTurn(thread, turn, serial, true);
                          });
                      });
}

void CodexEngine::settle(int serial) {
    if (m_settling != serial)
        return;
    m_settling = 0;
    startTurn();
}

void CodexEngine::reset() {
    interrupt();
    m_later.clear();
    if (m_threadUsed)
        startThread();
}

void CodexEngine::receive(const QJsonObject &message) {
    if (message.contains("id"))
        return answerRequest(message);

    const QString method = message["method"].toString();
    const QJsonObject params = message["params"].toObject();
    if (method == "account/rateLimits/updated") {
        for (const char *window : {"primary", "secondary"}) {
            const QJsonValue limit = params["rateLimits"][QLatin1String(window)];
            if (limit["usedPercent"].toInt() >= 100)
                m_resetsAt = qMax(m_resetsAt, limit["resetsAt"].toInteger());
        }
        return;
    }
    if (params["threadId"].toString() != m_thread || isOver(params))
        return;
    if (method == "turn/completed")
        m_over.insert(params["turn"]["id"].toString());
    if (method == "turn/completed" && m_settling)
        return settle(m_settling);
    if (!m_busy || m_waiting || m_settling)
        return;

    if (method == "turn/started") {
        adoptTurn(params["turn"]["id"].toString());
    } else if (method == "item/started") {
        itemStarted(params["item"]["type"].toString());
        // With what was added Codex asks the AI again, and says so with this.
        if (params["item"]["type"] == "userMessage" && !m_added.isEmpty() && params["item"]["content"][0]["text"] == m_added) {
            m_added.clear();
            emit caughtUp();
        }
    } else if (method == "item/agentMessage/delta") {
        m_retryingSince.invalidate();
        if (!m_heldBack)
            write(params["delta"].toString());
    } else if (method == "item/completed") {
        m_retryingSince.invalidate();
        if (params["item"]["type"].toString() != "agentMessage")
            return;
        const QString text = params["item"]["text"].toString();
        m_answer = text;
        if (m_newMessage) // It came in one piece.
            write(text);
    } else if (method == "thread/tokenUsage/updated") {
        const QJsonValue last = params["tokenUsage"]["last"];
        emit tokensUsed(last["inputTokens"].toInt(), last["cachedInputTokens"].toInt(), last["outputTokens"].toInt());
    } else if (method == "error") {
        // The one that ends the turn comes with turn/completed as well.
        if (params["willRetry"].toBool())
            retrying(params["error"].toObject());
    } else if (method == "turn/completed") {
        turnCompleted(params["turn"].toObject());
    }
}

// What an earlier turn still had to say can come in when the next one has begun, and
// its end isn't the end of that one.
bool CodexEngine::isOver(const QJsonObject &params) const {
    const QString turn = params["turnId"].toString(params["turn"]["id"].toString());
    return !turn.isEmpty() && m_over.contains(turn);
}

void CodexEngine::write(const QString &text) {
    if (text.isEmpty())
        return;
    // A model can say something, call a tool, and say something else.
    const bool apart = std::exchange(m_newMessage, false) && m_wrote;
    m_wrote = true;
    emit textDelta(apart ? "\n\n" + text : text);
}

void CodexEngine::itemStarted(const QString &type) {
    m_retryingSince.invalidate();
    m_heldBack = false;
    if (type == "agentMessage") {
        m_newMessage = true;
        m_writing = true;
        if (!m_turn.isEmpty())
            passOnAsides();
    }
    if (!actsAlone(type))
        return;
    endTurn();
    fail(Problem::Failed, tr("Codex wanted to do something by itself, outside what Omargo allows, so Omargo stopped it."));
}

// Everything Codex asks for is answered, or it would wait forever. Only
// Omargo's own tools get anything but a no.
void CodexEngine::answerRequest(const QJsonObject &message) {
    const QString method = message["method"].toString();
    const QJsonObject params = message["params"].toObject();
    const QJsonValue id = message["id"];
    const auto reply = [this, &id](const QJsonObject &result) { m_server->send({{"id", id}, {"result", result}}); };

    if (method == "item/tool/call") {
        const QString name = params["tool"].toString(), callId = params["callId"].toString();
        const bool current = m_busy && !m_waiting && !m_settling && params["threadId"].toString() == m_thread && !isOver(params);
        const bool ours = std::any_of(m_tools.cbegin(), m_tools.cend(),
                                      [&name](const QJsonValue &tool) { return tool["name"].toString() == name; });
        if (!current || !ours) {
            const QJsonObject no{{"type", "inputText"},
                                 {"text", current ? "There is no such tool." : "The user stopped this."}};
            return reply({{"success", false}, {"contentItems", QJsonArray{no}}});
        }
        m_calls.insert(callId, id);
        m_writing = false;
        emit toolCall(callId, name, params["arguments"].toObject());
    } else if (method == "item/commandExecution/requestApproval" || method == "item/fileChange/requestApproval") {
        reply({{"decision", "decline"}});
    } else if (method == "execCommandApproval" || method == "applyPatchApproval") {
        reply({{"decision", "abort"}});
    } else if (method == "item/permissions/requestApproval") {
        reply({{"permissions", QJsonObject()}});
    } else if (method == "mcpServer/elicitation/request") {
        reply({{"action", "decline"}});
    } else if (method == "item/tool/requestUserInput") {
        reply({{"answers", QJsonObject()}});
    } else {
        m_server->send({{"id", id}, {"error", QJsonObject{{"code", -32601}, {"message", "Omargo doesn't do this."}}}});
    }
}

// Without a network Codex would go on trying for as long as it takes.
void CodexEngine::retrying(const QJsonObject &error) {
    m_lastError = error;
    if (!m_retryingSince.isValid())
        m_retryingSince.start();
    if (m_retryingSince.elapsed() < patience)
        return;
    endTurn();
    fail(error);
}

void CodexEngine::turnCompleted(const QJsonObject &turn) {
    if (turn["status"].toString() == "completed")
        return finish();
    const QJsonObject error = turn["error"].toObject();
    // "other" says less than what went wrong on the way to it.
    fail(error["codexErrorInfo"].toString() == "other" && m_retryingSince.isValid() ? m_lastError : error);
}

void CodexEngine::finish() {
    m_busy = false;
    m_restarted = false;
    m_turn.clear();
    m_calls.clear();
    // A copy, because whoever hears it may send the next request right away.
    emit turnFinished(QString(m_answer));
}

void CodexEngine::fail(const QJsonObject &error) {
    const Trouble trouble = explain(error, m_resetsAt);
    if (trouble.problem == Problem::SignIn)
        closeServer(); // The next one reads the sign-in again.
    fail(trouble.problem, trouble.message);
}

void CodexEngine::fail(Problem problem, const QString &message) {
    m_turn.clear();
    m_calls.clear();
    m_waiting.reset();
    m_later.clear();
    if (std::exchange(m_busy, false))
        emit failed(problem, message);
}
