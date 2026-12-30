#include "claudeengine.h"

#include <QDateTime>
#include <QDir>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>

#include <memory>

const QString ClaudeEngine::prefix = "mcp__omargo__";

// Always Anthropic itself, with the sign-in of Claude Code: a key in the environment
// would be paid for by use, and an address there would get the pictures of the screen.
QProcessEnvironment ClaudeEngine::environment() {
    // Where it keeps its sign-in stays as the user has it.
    const QString home = qEnvironmentVariable("CLAUDE_CONFIG_DIR");
    QProcessEnvironment environment = ProgramRun::environmentWithout({"ANTHROPIC_", "CLAUDE", "MCP_", "MAX_MCP_"});
    if (!home.isEmpty())
        environment.insert("CLAUDE_CONFIG_DIR", home);
    environment.insert("CLAUDE_CODE_DISABLE_NONESSENTIAL_TRAFFIC", "1");
    environment.insert("CLAUDE_CODE_DISABLE_AUTO_MEMORY", "1");
    // Without a network it would go on trying for minutes.
    environment.insert("CLAUDE_CODE_MAX_RETRIES", "2");
    // Omargo may ask the user something first, and a picture is more than it takes from most.
    environment.insert("MCP_TOOL_TIMEOUT", "3600000");
    environment.insert("MAX_MCP_OUTPUT_TOKENS", "200000");
    return environment;
}

// It keeps nothing of the conversation, but does make an empty folder for it. Each account
// can have a folder of its own, and Omarchy picks one as it starts Claude Code.
QString ClaudeEngine::kept() const {
    const QString home = run()->variable("CLAUDE_CONFIG_DIR");
    static const QRegularExpression other("[^A-Za-z0-9]");
    return (home.isEmpty() ? QDir::homePath() + "/.claude" : home) + "/projects/" + run()->folder().replace(other, "-");
}

void ClaudeEngine::control(const QString &id, const QJsonObject &request) {
    run()->send({{"type", "control_request"}, {"request_id", id}, {"request", request}});
}

void ClaudeEngine::open() {
    const QStringList tools = run()->port()->forTools();
    const QJsonObject servers{{"mcpServers", QJsonObject{{"omargo", QJsonObject{{"command", bridge()}, {"args", QJsonArray::fromStringList(tools)}}}}}};
    QStringList arguments{
        "-p", "--input-format", "stream-json", "--output-format", "stream-json", "--verbose", "--include-partial-messages",
        // Nothing of this conversation stays on this PC.
        "--no-session-persistence",
        // Omargo's tools only: none of its own, and nothing the user set up for their work in it.
        "--tools", "", "--allowedTools", "mcp__omargo", "--strict-mcp-config", "--mcp-config",
        QString::fromUtf8(QJsonDocument(servers).toJson(QJsonDocument::Compact)), "--setting-sources", "",
        "--disable-slash-commands", "--no-chrome",
        // Low effort: what Omargo asks is one small step at a time, and the user is
        // watching the pointer wait.
        "--effort", "low",
        "--system-prompt-file", run()->folder() + "/instructions"};
    if (!model().isEmpty())
        arguments << "--model" << model();
    // A file, because everybody on this PC can read what a program is started with.
    run()->write("instructions", instructions().toUtf8());
    m_error.clear();
    m_strange.clear();
    run()->start(arguments, environment());
    control("hello", {{"subtype", "initialize"}});
}

void ClaudeEngine::receive(const QJsonObject &message) {
    const QString type = message["type"].toString();
    if (type == "control_response") {
        if (message["response"]["request_id"] != "hello")
            return;
        if (message["response"]["subtype"] != "success")
            return unfit();
        run()->remember({{kept()}, {}});
        opened();
    } else if (type == "control_request") {
        // Whatever it asks itself, the answer is no. Without one it would wait for ever.
        run()->send({{"type", "control_response"},
                     {"response", QJsonObject{{"subtype", "error"}, {"request_id", message["request_id"]}, {"error", "Omargo doesn't do this."}}}});
    } else if (type == "result") {
        ended(message);
    } else if (!working()) {
        return;
    } else if (type == "system" && message["subtype"] == "init") {
        started(message);
    } else if (type == "stream_event" && !m_sure) {
        unfit(); // It is at work, and didn't say with what.
    } else if (type == "stream_event") {
        event(message["event"].toObject());
    } else if (type == "assistant") {
        if (const QString error = message["error"].toString(); !error.isEmpty())
            m_error = error;
    } else if (type == "user") {
        answered(message["message"]["content"].toArray());
    } else if (type == "rate_limit_event") {
        const QJsonValue limit = message["rate_limit_info"];
        if (limit["status"] == "rejected")
            m_resetsAt = limit["resetsAt"].toInteger();
    }
}

// What it says it has, as each request begins. Without its own tools it can't do
// anything by itself, whatever the AI writes.
void ClaudeEngine::started(const QJsonObject &init) {
    const QJsonArray all = init["tools"].toArray();
    bool only = !all.isEmpty();
    for (const QJsonValue &tool : all)
        only = only && tool.toString().startsWith(prefix);
    if (!only)
        return unfit();
    // A key of the user's own is paid for by use.
    if (const QString key = init["apiKeySource"].toString("none"); key != "none" && key != "oauth")
        return failSignIn();
    m_sure = true;
}

void ClaudeEngine::event(const QJsonObject &event) {
    const QString type = event["type"].toString();
    if (type == "message_start") {
        newPart();
    } else if (type == "content_block_start") {
        const QJsonValue block = event["content_block"];
        const QString kind = block["type"].toString();
        if (kind == "tool_use" && !block["name"].toString().startsWith(prefix))
            m_strange.insert(block["id"].toString());
        else if (kind.endsWith("tool_use") && kind != "tool_use")
            wandered(); // One that Anthropic itself does, such as a search of the web.
    } else if (type == "content_block_delta" && event["delta"]["type"] == "text_delta") {
        say(event["delta"]["text"].toString());
    }
}

// An AI can also write a call of a tool that isn't there, and that comes to nothing.
void ClaudeEngine::answered(const QJsonArray &results) {
    for (const QJsonValue &result : results)
        if (m_strange.remove(result["tool_use_id"].toString()) && !result["is_error"].toBool())
            return wandered();
}

void ClaudeEngine::begin(const Message &message) {
    m_error.clear();
    m_sure = false;
    QJsonArray content;
    for (const Picture &picture : message.pictures)
        content.append(QJsonObject{{"type", "image"},
                                   {"source", QJsonObject{{"type", "base64"}, {"media_type", picture.mimeType},
                                                          {"data", QString::fromLatin1(picture.data.toBase64())}}}});
    content.append(QJsonObject{{"type", "text"}, {"text", message.text}});
    run()->send({{"type", "user"}, {"message", QJsonObject{{"role", "user"}, {"content", content}}},
                 {"parent_tool_use_id", QJsonValue()}, {"session_id", ""}});
}

void ClaudeEngine::cut() { control(QString::number(++m_lastControl), {{"subtype", "interrupt"}}); }

void ClaudeEngine::change(const QString &model) { control(QString::number(++m_lastControl), {{"subtype", "set_model"}, {"model", model}}); }

void ClaudeEngine::ended(const QJsonObject &result) {
    if (!working())
        return settled();
    if (!result["is_error"].toBool() && result["subtype"] == "success")
        return m_sure ? finish() : unfit();
    explain(m_error, result["result"].toString() + ' ' + QJsonDocument(result["errors"].toArray()).toJson(QJsonDocument::Compact));
}

void ClaudeEngine::explain(const QString &kind, const QString &words) {
    const auto says = [&words](const char *some) { return words.contains(QLatin1String(some), Qt::CaseInsensitive); };
    if (kind == "authentication_failed" || kind == "oauth_org_not_allowed" || says("auth login") || says("run /login"))
        return failSignIn();
    if (kind == "billing_error" || kind == "rate_limit" || says("usage limit") || says("hit your limit"))
        return failLimit(QDateTime::fromSecsSinceEpoch(m_resetsAt));
    if (says("prompt is too long") || says("request too large") || kind == "request_too_large")
        return fail(Problem::TooLong, tr("This conversation got too long for Claude. Start afresh, and Omargo asks your last request again."));
    if (kind == "model_not_found" || says("issue with the selected model"))
        return fail(Problem::Unsupported, tr("Claude Code can't use this model with your plan. Pick another model in Settings."));
    if (kind == "overloaded" || kind == "server_error" || says("overloaded") || says("API Error: 5"))
        return fail(Problem::Failed, tr("This model is very busy right now. Try again in a moment, or pick another one in Settings."));
    if (says("usage policy") || says("unable to respond to this request"))
        return fail(Problem::Refused, tr("Anthropic declined this request. Try asking it in another way."));
    if (says("connection error") || says("unable to connect") || says("ENOTFOUND") || says("ECONNREFUSED") || says("timed out"))
        return fail(Problem::Unreachable, tr("Claude Code can't reach Anthropic. Check your internet connection and try again."));
    fail(Problem::Failed, tr("Claude Code ran into a problem. Try again."));
}

QList<ProgramEngine::Model> ClaudeEngine::models(const QJsonObject &hello) {
    QList<Model> models;
    for (const QJsonValue &one : hello["models"].toArray())
        if (const QString id = one["value"].toString(); !id.isEmpty())
            models.append({id, one["displayName"].toString(id), one["description"].toString()});
    return models;
}

void ClaudeEngine::look(const QString &program, QObject *context, Told told) {
    // Two questions to two of them, the second only for whoever is signed in.
    const auto account = std::make_shared<Account>();
    auto *process = new QProcess(context);
    const auto done = std::make_shared<bool>(false);
    const auto answer = [process, told, account, done] {
        if (std::exchange(*done, true))
            return;
        process->disconnect();
        process->kill();
        process->deleteLater();
        told(*account);
    };
    // One that is still at work when it is deleted ends right then, and would answer.
    QObject::connect(context, &QObject::destroyed, process, [process] {
        process->disconnect();
        process->kill();
    });
    QObject::connect(process, &QProcess::errorOccurred, process, [answer](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            answer();
    });
    QObject::connect(process, &QProcess::finished, process, [=](int code, QProcess::ExitStatus) {
        account->installed = code != 127;
        const QJsonObject status = QJsonDocument::fromJson(process->readAllStandardOutput()).object();
        if (account->installed && status.isEmpty())
            account->trouble = Trouble::Unfit;
        // One that Claude Code made a key for has no plan either.
        account->signedIn = status["loggedIn"].toBool() && status["authMethod"] == "claude.ai" && status["apiKeySource"].toString().isEmpty();
        const QString plan = status["subscriptionType"].toString();
        account->plan = plan.isEmpty() ? QString() : plan.left(1).toUpper() + plan.mid(1);
        if (!account->signedIn)
            return answer();
        auto *run = new ProgramRun(program, context);
        const auto list = [run, answer, account](const QJsonObject &hello) {
            account->models = models(hello);
            run->close();
            answer();
        };
        const auto unfit = [list, account] {
            account->trouble = Trouble::Unfit;
            list({});
        };
        run->onGone = [unfit](bool) { unfit(); };
        run->onMessage = [list, unfit](const QJsonObject &message) {
            if (message["type"] == "control_response")
                message["response"]["subtype"] == "success" ? list(message["response"]["response"].toObject()) : unfit();
        };
        if (!run->prepare({}))
            return list({});
        run->start({"-p", "--input-format", "stream-json", "--output-format", "stream-json", "--verbose", "--no-session-persistence", "--tools", "",
                    "--strict-mcp-config", "--setting-sources", "", "--disable-slash-commands", "--no-chrome"}, environment());
        run->send({{"type", "control_request"}, {"request_id", "hello"}, {"request", QJsonObject{{"subtype", "initialize"}}}});
        QTimer::singleShot(10000, run, [list] { list({}); });
    });
    QTimer::singleShot(10000, process, [answer, account, process] {
        if (process->state() == QProcess::NotRunning)
            return; // It has answered, and the second question has a time of its own.
        account->installed = true;
        account->trouble = Trouble::Silent;
        answer();
    });
    process->setProgram(program);
    process->setArguments({"auth", "status"});
    process->setProcessEnvironment(environment());
    process->setWorkingDirectory("/");
    process->setStandardErrorFile(QProcess::nullDevice());
    process->start();
    process->closeWriteChannel();
}
