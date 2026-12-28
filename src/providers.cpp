#include "providers.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QNetworkProxy>
#include <QPointer>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QTimer>

#include <memory>
#include <optional>

#include "anthropicengine.h"
#include "chatengine.h"
#include "codexengine.h"
#include "modellists.h"
#include "presstest.h"
#include "responsesengine.h"

namespace {

// A port on this PC answers in a millisecond or not at all.
const int kKnockHere = 250;
const int kKnockNearby = 2000;
const int kLocalTimeout = 4000;
const int kHostedTimeout = 15000;
// What a graphics card with 8 GB says it has, at the least.
const double kLargeCard = 7.5 * (1 << 30);

struct Kind {
    const char *id;
    const char *kind;
    const char *link;
    bool addressable;
};

// In the order the user sees them.
const Kind kKinds[] = {
    {"ollama", "local", "https://ollama.com/download", true},
    {"llamacpp", "local", "https://github.com/ggml-org/llama.cpp", true},
    {"lmstudio", "local", "https://lmstudio.ai/download", true},
    {"omarchy", "local", "https://omarchy.org", false},
    {"custom", "local", "", true},
    {"chatgpt", "subscription", "https://chatgpt.com/settings/usage", false},
    {"codex", "subscription", "https://developers.openai.com/codex", false},
    {"openai", "key", "https://platform.openai.com/api-keys", false},
    {"anthropic", "key", "https://platform.claude.com/settings/keys", false},
    {"gemini", "key", "https://aistudio.google.com/apikey", false},
    {"mistral", "key", "https://console.mistral.ai/api-keys", false},
    {"openrouter", "key", "https://openrouter.ai/settings/keys", false},
};

const Kind *kindOf(const QString &id) {
    for (const Kind &kind : kKinds)
        if (id == QLatin1String(kind.id))
            return &kind;
    return nullptr;
}

bool isKind(const QString &id, const char *kind) {
    const Kind *found = kindOf(id);
    return found && qstrcmp(found->kind, kind) == 0;
}

// Which of a service's models to start with: quick ones that see well first,
// then the ones that think longer.
QStringList tasteOf(const QString &id) {
    if (id == "openai" || id == "chatgpt")
        return {"^gpt-[\\d.]+-terra$", "^gpt-[\\d.]+-sol$", "^gpt-[\\d.]+-luna$"};
    if (id == "anthropic")
        return {"^claude-sonnet-", "^claude-opus-", "^claude-haiku-"};
    if (id == "gemini")
        return {"^gemini-helium$", "^gemini-[\\d.]+-neon$", "^gemini-[\\d.]+-flash$"};
    if (id == "mistral")
        return {"^mistral-[\\d.-]+-flash$", "^mistral-medium-", "^mistral-small-"};
    if (id == "openrouter")
        return {"^anthropic/claude-sonnet-[\\d.]+$", "^openai/gpt-[\\d.]+-terra$", "^google/gemini-helium$"};
    return {};
}

// For before the service has said what it has.
QString firstGuess(const QString &id) {
    if (id == "openai" || id == "chatgpt")
        return "gpt-6.1-terra";
    if (id == "anthropic")
        return "claude-sonnet-5-6";
    if (id == "gemini")
        return "gemini-helium";
    if (id == "mistral")
        return "mistral-5-flash";
    if (id == "openrouter")
        return "anthropic/claude-sonnet-5.6";
    return {};
}

enum class Reach { ThisPc, Nearby, Internet };

Reach reachOf(const QString &address) {
    if (JsonRequests::isThisPc(QUrl(address)))
        return Reach::ThisPc;
    // A name can point anywhere, so only a number counts as nearby.
    const QHostAddress ip(QUrl(address).host());
    return ip.isPrivateUse() || ip.isLinkLocal() ? Reach::Nearby : Reach::Internet;
}

// What a user may type or paste as the address of a server, as its base
// address; empty when it isn't one.
QString tidied(const QString &id, QString address) {
    address = address.trimmed();
    if (!address.contains("://"))
        address.prepend("http://");
    QUrl url(address, QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty() || (url.scheme() != "http" && url.scheme() != "https"))
        return {};
    // A password in the address would end up in the settings file.
    url.setUserInfo({});
    url.setQuery(QString());
    url.setFragment({});
    QString path = url.path();
    static const QRegularExpression end("(/chat/completions|/responses|/models)?/*$");
    path.remove(end);
    if (id != "custom" && path.endsWith("/v1"))
        path.chop(3);
    if (id == "custom" && path.isEmpty())
        path = "/v1";
    url.setPath(path);
    return url.toString();
}

QJsonObject readJson(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// What a look at a provider found. An empty state means nobody was there.
struct Found {
    QString state;
    QString status;
    QString command;
    QString address;
    QList<AiModel> models;
    bool listed = false; // The provider said which models it has, even if that is none.
};

struct Suggestion {
    QString name;
    QString size;   // Of the download, in GB.
    QString memory; // Of the graphics card, in GB.
    QString command;
};

struct Entry {
    QString id;
    QString state = "checking";
    QString status;
    QString command;
    QString address;
    QList<AiModel> models;
    bool listed = false;
    // The model used while the user hasn't picked one. It stays the same while
    // it is there, so that a new one in the list doesn't end a conversation.
    QString automatic;
    int round = 0; // Which look is the last one; answers to earlier ones are ignored.
    bool busy = false;
    QList<std::function<void()>> waiting;
};

using Told = std::function<void(const Found &found)>;

} // namespace

struct Providers::Private {
    Providers *q;
    Settings *settings;
    QPointer<Secrets> secrets;
    ProviderPlaces places;
    JsonRequests *web;
    ChatGptLogin *chatGpt;
    OpenRouterLogin *openRouter;

    QList<Entry> entries;
    QHash<QString, QString> keys; // As the keyring gave them.
    QHash<QString, QList<std::function<void(const QString &)>>> reading;
    QHash<QString, bool> abilities; // Of Ollama's models, by digest: these never change.
    QHash<QString, PressTest *> tests;
    QSet<QString> savingKey; // The keyring has yet to answer.
    QHash<QString, int> keyChanges; // Which change of a key is the last one.
    QString inUse;

    Engine *engine = nullptr;
    ProviderPlaces::Recipe made;
    std::optional<ProviderPlaces::Recipe> announced;

    Entry *entry(const QString &id) {
        for (Entry &entry : entries)
            if (entry.id == id)
                return &entry;
        return nullptr;
    }

    // What each is, in words.
    static QString nameOf(const QString &id);
    static QString aboutOf(const QString &id);
    static QString privacyOf(const QString &id, const QString &address);

    QString addressOf(const Entry &entry) const;
    QString chosen(const Entry &entry) const;
    // A server that was found, but has no list. It works all the same, as long
    // as the user knows a name.
    static bool byName(const Entry &entry) {
        return entry.id == "custom" && entry.state == "ready" && !entry.listed && !entry.address.isEmpty();
    }
    Found shown(const Entry &entry) const;
    QVariantMap map(const Entry &entry) const;

    bool takesKey(const QString &id) const { return !QStringList{"omarchy", "chatgpt", "codex"}.contains(id) && kindOf(id); }
    bool keySaved(const QString &id) const { return settings->providerOption(id, "key") == "saved"; }
    void withKey(const QString &id, const std::function<void(const QString &)> &done);

    void look(const QString &id, bool mayAskKeyring);
    void finish(const QString &id, int round, const Found &found);
    void lookLocal(const QString &id, int round, const QString &key);
    void ask(const QString &id, const QString &base, const QString &key, const Told &told);
    void askOllama(const QString &base, const QString &key, const Told &told);
    void askLlamaCpp(const QString &base, const QString &key, const Told &told);
    void askLmStudio(const QString &base, const QString &key, const Told &told);
    void askCustom(const QString &base, const QString &key, const Told &told);
    void lookHosted(const QString &id, int round, const QString &key);
    void lookChatGpt(int round, bool again = false);
    void lookCodex(int round);
    Found omarchy();
    Found absent(const QString &id) const;
    Found local(const QString &id, const QString &base, QList<AiModel> models) const;
    static Suggestion suggestion(const QString &id, bool large);
    static QString orLarger(const QString &id);
    static Found trouble(const JsonAnswer &answer);
    void knock(const QString &address, const std::function<void(bool)> &done);

    double videoMemory() const;
    void saveKey(const QString &id, const QString &key, const std::function<void(bool ok, const QString &error)> &told);
    void forgetKey(const QString &id);
    void dropModels(Entry &entry);

    ProviderPlaces::Recipe recipe(const Entry &entry) const;
    bool canBeFast(const Entry &entry) const;
    bool hears(const Entry &entry) const;
    bool ready(const Entry &entry, QString *why) const;
    Engine *build(const ProviderPlaces::Recipe &recipe);
    void settle();
    void runTest(const QString &id);
};

QString Providers::Private::nameOf(const QString &id) {
    if (id == "ollama")
        return "Ollama";
    if (id == "llamacpp")
        return "llama.cpp";
    if (id == "lmstudio")
        return "LM Studio";
    if (id == "omarchy")
        return "Omarchy";
    if (id == "custom")
        return tr("Another server");
    if (id == "chatgpt")
        return "ChatGPT";
    if (id == "codex")
        return "Codex";
    if (id == "openai")
        return "OpenAI";
    if (id == "anthropic")
        return "Claude";
    if (id == "gemini")
        return "Gemini";
    if (id == "mistral")
        return "Mistral";
    return "OpenRouter";
}

QString Providers::Private::aboutOf(const QString &id) {
    if (id == "ollama")
        return tr("Runs open models on this PC. The easiest way to start with one.");
    if (id == "llamacpp")
        return tr("Runs open models on this PC, with every knob within reach.");
    if (id == "lmstudio")
        return tr("Runs open models on this PC, with an app to find and try them.");
    if (id == "omarchy")
        return tr("The models Omarchy sets up on this PC itself, with “omarchy models”.");
    if (id == "custom")
        return tr("Any server that understands OpenAI's language, on this PC or somewhere else.");
    if (id == "chatgpt")
        return tr("Uses the ChatGPT plan you already have. No key needed.");
    if (id == "codex")
        return tr("Uses the Codex program on this PC, with the account it is signed in to.");
    if (id == "openai")
        return tr("OpenAI's models with a key of your own. You pay for what you use.");
    if (id == "anthropic")
        return tr("Anthropic's Claude models with a key of your own. You pay for what you use.");
    if (id == "gemini")
        return tr("Google's models with a key of your own. In the EEA, the UK and Switzerland it has to be a paid key.");
    if (id == "mistral")
        return tr("Mistral's models with a key of your own.");
    return tr("Models from many companies with one account.");
}

QString Providers::Private::privacyOf(const QString &id, const QString &address) {
    if (id == "chatgpt" || id == "openai")
        return tr("Pictures of your screen go to OpenAI.");
    if (id == "codex")
        return tr("Pictures of your screen go to OpenAI, through Codex, and so does the sound of what you say to Omargo.");
    if (id == "anthropic")
        return tr("Pictures of your screen go to Anthropic.");
    if (id == "gemini")
        return tr("Pictures of your screen go to Google. With a free key, Google may learn from them and people may look at them.");
    if (id == "mistral")
        return tr("Pictures of your screen go to Mistral.");
    if (id == "openrouter")
        return tr("Pictures of your screen go to OpenRouter, and from there to the company behind the model you pick.");

    const QString host = QUrl(address).host();
    if (address.isEmpty())
        return tr("Pictures of your screen go to the server you fill in.");
    if (reachOf(address) == Reach::Nearby)
        return tr("Pictures of your screen leave this PC, and go to %1 on your own network.").arg(host);
    if (reachOf(address) == Reach::Internet)
        return QUrl(address).scheme() == "https"
            ? tr("Pictures of your screen leave this PC, and go to %1.").arg(host)
            : tr("Pictures of your screen leave this PC, and go to %1 without encryption: others on the way can see them.")
                  .arg(host);
    if (id == "lmstudio")
        return tr("Pictures of your screen stay on this PC, unless you use a model on another of your computers through LM Link.");
    return tr("Pictures of your screen stay on this PC.");
}

// The address the user gave, or else where it was last found, or usually is.
QString Providers::Private::addressOf(const Entry &entry) const {
    const QString own = settings->providerOption(entry.id, "address");
    if (!own.isEmpty())
        return own;
    if (!entry.address.isEmpty())
        return entry.address;
    if (entry.id == "ollama")
        return places.ollama;
    if (entry.id == "llamacpp")
        return places.llamaCpp.value(0);
    if (entry.id == "lmstudio")
        return places.lmStudio;
    return {};
}

QString Providers::Private::chosen(const Entry &entry) const {
    const QString own = settings->providerOption(entry.id, "model");
    if (!own.isEmpty())
        return own;
    return entry.automatic.isEmpty() ? firstGuess(entry.id) : entry.automatic;
}

// The state as the user sees it: a provider can be fine while the model isn't.
Found Providers::Private::shown(const Entry &entry) const {
    Found found{entry.state, entry.status, entry.command, {}, {}, false};
    if (entry.state == "checking") {
        found.status = tr("Looking…");
        return found;
    }
    if (entry.state != "ready")
        return found;
    const QString model = chosen(entry);
    if (model.isEmpty())
        return {"model", byName(entry) ? tr("Fill in the name of the model to use.") : tr("Pick a model."), {}, {}, {}, false};
    if (!entry.listed)
        return found;
    for (const AiModel &candidate : entry.models)
        if (candidate.id == model)
            return found;
    return {"model", tr("%1 isn't there right now. Pick another model, or bring it back.").arg(model), {}, {}, {}, false};
}

QVariantMap Providers::Private::map(const Entry &entry) const {
    const Kind &kind = *kindOf(entry.id);
    const Found now = shown(entry);
    const QString address = addressOf(entry), model = chosen(entry);
    QVariantList models;
    bool there = model.isEmpty() || !entry.listed;
    for (const AiModel &candidate : entry.models) {
        there = there || candidate.id == model;
        models << QVariantMap{{"id", candidate.id}, {"name", candidate.name}, {"fits", true}, {"note", candidate.note}};
    }
    if (!there)
        models.prepend(QVariantMap{{"id", model}, {"name", model}, {"fits", false}, {"note", tr("Not there right now")}});

    const bool local = qstrcmp(kind.kind, "local") == 0;
    return {{"id", entry.id},
            {"name", nameOf(entry.id)},
            {"kind", kind.kind},
            {"about", aboutOf(entry.id)},
            {"privacy", privacyOf(entry.id, entry.id == "omarchy" ? "http://127.0.0.1" : address)},
            {"leavesPc", !local || (entry.id != "omarchy" && reachOf(address) != Reach::ThisPc)},
            {"state", now.state},
            {"hasKey", keySaved(entry.id)},
            {"status", now.status},
            {"address", kind.addressable ? address : QString()},
            {"addressable", kind.addressable},
            {"model", model},
            {"models", models},
            {"byName", byName(entry)},
            {"link", kind.link},
            {"command", now.command},
            {"account", entry.id == "chatgpt" ? chatGpt->account() : QString()},
            {"hears", hears(entry)},
            {"canBeFast", canBeFast(entry)},
            {"fast", settings->providerOption(entry.id, "fast") == "yes"}};
}

// Reads a key once and remembers it. Two who ask at the same time cause one question.
void Providers::Private::withKey(const QString &id, const std::function<void(const QString &)> &done) {
    if (keys.contains(id) || !keySaved(id) || !secrets) {
        done(keys.value(id));
        return;
    }
    auto &waiting = reading[id];
    waiting << done;
    if (waiting.size() > 1)
        return;
    secrets->get(id, [this, id, guard = QPointer<Providers>(q)](const QString &value) {
        if (!guard)
            return;
        // Meanwhile the user may have saved another one, or taken it away.
        if (!value.isEmpty() && keySaved(id) && !keys.contains(id))
            keys.insert(id, value);
        const auto waiting = reading.take(id);
        for (const auto &done : waiting)
            done(keys.value(id));
    });
}

void Providers::Private::look(const QString &id, bool mayAskKeyring) {
    Entry *found = entry(id);
    if (!found)
        return;
    const int round = ++found->round;
    found->busy = true;

    // Answers never come while the question is still being asked, so that
    // refresh() starts everything before anything is shown.
    auto later = [this, id, round](const Found &answer) {
        QTimer::singleShot(0, q, [this, id, round, answer] { finish(id, round, answer); });
    };

    if (id == "omarchy") {
        later(omarchy());
    } else if (id == "codex") {
        lookCodex(round);
    } else if (id == "chatgpt") {
        if (!chatGpt->signedIn())
            later({"signin", chatGpt->note().isEmpty() ? tr("Sign in to use your ChatGPT plan.") : chatGpt->note(), {}, {}, {}, false});
        else if (mayAskKeyring || chatGpt->loaded())
            lookChatGpt(round);
        else
            later({"ready", tr("Using ChatGPT plan"), {}, {}, {}, false});
    } else if (keySaved(id) && !keys.contains(id) && !mayAskKeyring) {
        later({"ready", tr("Your key is saved."), {}, {}, {}, false});
    } else if (isKind(id, "key") && !keySaved(id)) {
        later({id == "openrouter" ? "signin" : "key",
               id == "openrouter" ? tr("Sign in to OpenRouter, or fill in a key.") : tr("Fill in your key."), {}, {}, {}, false});
    } else {
        withKey(id, [this, id, round](const QString &key) {
            Entry *entry = this->entry(id);
            if (entry->round != round)
                return;
            if (key.isEmpty() && keySaved(id))
                finish(id, round, {"key", tr("Your key couldn't be read from your keyring. Unlock it, or fill in the key again."),
                                   {}, {}, {}, false});
            else if (isKind(id, "local"))
                lookLocal(id, round, key);
            else
                lookHosted(id, round, key);
        });
    }
}

void Providers::Private::finish(const QString &id, int round, const Found &found) {
    Entry &entry = *this->entry(id);
    if (entry.round != round)
        return;
    ++entry.round; // Whatever else this look brings in is too late.
    entry.busy = false;
    entry.state = found.state;
    entry.status = found.status;
    entry.command = found.command;
    if (!found.address.isEmpty())
        entry.address = found.address;
    // A server that is off keeps the models it had, so the choice still shows.
    if (found.listed) {
        entry.models = found.models;
        entry.listed = true;
        // The first list may come after a conversation has begun.
        if (entry.automatic.isEmpty() && engine && made.provider == id)
            entry.automatic = made.model;
        bool there = false;
        for (const AiModel &model : found.models)
            there = there || model.id == entry.automatic;
        if (!there)
            entry.automatic = found.models.isEmpty() ? QString() : found.models.first().id;
        // ChatGPT's list stays in OpenAI's order, so the quick one isn't on top.
        if (!there && id == "chatgpt") {
            QList<AiModel> sorted = found.models;
            ModelLists::sortByTaste(sorted, tasteOf(id));
            entry.automatic = sorted.isEmpty() ? QString() : sorted.first().id;
        }
    }
    const auto waiting = std::exchange(entry.waiting, {});
    emit q->changed();
    settle();
    for (const auto &done : waiting)
        done();
}

// Whether something listens there at all. That is known at once on this PC,
// while a request to a dead port can take far longer to give up.
void Providers::Private::knock(const QString &address, const std::function<void(bool)> &done) {
    const QUrl url(address);
    auto *socket = new QTcpSocket(q);
    auto answered = std::make_shared<bool>(false);
    auto answer = [socket, answered, done](bool there) {
        if (*answered)
            return;
        *answered = true;
        socket->abort();
        socket->deleteLater();
        done(there);
    };
    QObject::connect(socket, &QTcpSocket::connected, q, [answer] { answer(true); });
    QObject::connect(socket, &QTcpSocket::errorOccurred, q, [answer] { answer(false); });
    QTimer::singleShot(reachOf(address) == Reach::ThisPc ? kKnockHere : kKnockNearby, socket, [answer] { answer(false); });
    socket->setProxy(QNetworkProxy::NoProxy);
    socket->connectToHost(url.host(), quint16(url.port(url.scheme() == "https" ? 443 : 80)));
}

void Providers::Private::lookLocal(const QString &id, int round, const QString &key) {
    const QString own = settings->providerOption(id, "address");
    QStringList bases{own};
    if (own.isEmpty())
        bases = id == "ollama" ? QStringList{places.ollama} : id == "lmstudio" ? QStringList{places.lmStudio}
            : id == "llamacpp" ? places.llamaCpp : QStringList();
    if (bases.isEmpty()) {
        QTimer::singleShot(0, q, [this, id, round] {
            finish(id, round, {"missing", tr("Fill in the address of your server."), {}, {}, {}, false});
        });
        return;
    }

    // All at the same time; the first in the list that is there wins, as soon
    // as those before it turn out not to be.
    auto answers = std::make_shared<QList<std::optional<Found>>>(bases.size());
    auto told = [this, id, round, answers](int which, const Found &found) {
        (*answers)[which] = found;
        for (const auto &answer : std::as_const(*answers)) {
            if (!answer)
                return;
            if (!answer->state.isEmpty()) {
                finish(id, round, *answer);
                return;
            }
        }
        finish(id, round, absent(id));
    };
    for (int i = 0; i < bases.size(); ++i) {
        const QString base = bases[i];
        // A server on the internet may be behind a proxy, which a knock doesn't see.
        if (reachOf(base) == Reach::Internet) {
            ask(id, base, key, [told, i](const Found &found) { told(i, found); });
            continue;
        }
        knock(base, [this, id, base, key, told, i](bool there) {
            if (there)
                ask(id, base, key, [told, i](const Found &found) { told(i, found); });
            else
                told(i, {});
        });
    }
}

void Providers::Private::ask(const QString &id, const QString &base, const QString &key, const Told &told) {
    if (id == "ollama")
        askOllama(base, key, told);
    else if (id == "llamacpp")
        askLlamaCpp(base, key, told);
    else if (id == "lmstudio")
        askLmStudio(base, key, told);
    else
        askCustom(base, key, told);
}

// What an answer that isn't a list of models means.
Found Providers::Private::trouble(const JsonAnswer &answer) {
    if (answer.status == 401 || answer.status == 403)
        return {"key", tr("This server wants a key, or doesn't accept the one it got."), {}, {}, {}, false};
    if (answer.status == 503)
        return {"missing", tr("The server is still loading its model. Try again in a moment."), {}, {}, {}, false};
    return {};
}

// A server that is there, with the models it has that can do the work.
Found Providers::Private::local(const QString &id, const QString &base, QList<AiModel> models) const {
    const double memory = videoMemory();
    ModelLists::sortLocal(models, qint64(memory));
    Found found{"ready", tr("Ready."), {}, base, models, true};
    if (!models.isEmpty())
        return found;

    const Suggestion better = suggestion(id, memory >= kLargeCard);
    found.state = "model";
    found.status = tr("%1 runs, but has no model that can see pictures and use tools. "
                      "%2 can. It's a download of about %3 GB, for a graphics card with %4 GB or more.")
                       .arg(nameOf(id), better.name, better.size, better.memory);
    if (memory <= 0)
        found.status += ' ' + orLarger(id);
    found.command = better.command;
    return found;
}

// For when it isn't known how much memory the graphics card has: the smaller
// model is the safe guess, and this lets the user do better.
QString Providers::Private::orLarger(const QString &id) {
    const Suggestion large = suggestion(id, true);
    return tr("Omargo can't tell how much memory your card has: with %1 GB or more, %2 is better, a download of about %3 GB.")
        .arg(large.memory, large.name, large.size);
}

// A model that can do the work, for a large graphics card or a small one.
Suggestion Providers::Private::suggestion(const QString &id, bool large) {
    Suggestion found;
    found.name = large ? "Qwen3.5-9B" : "Qwen3.5-4B";
    found.size = QLocale().toString(large ? 6.6 : 3.4, 'f', 1);
    found.memory = large ? "8" : "6";
    if (id == "ollama")
        found.command = "ollama pull " + QString(large ? "qwen3.5:9b" : "qwen3.5:4b");
    else if (id == "lmstudio")
        found.command = "lms get " + found.name.toLower();
    else
        found.command = "llama-server -hf unsloth/" + found.name + "-GGUF:UD-Q4_K_XL";
    return found;
}

Found Providers::Private::absent(const QString &id) const {
    const QString own = settings->providerOption(id, "address");
    if (!own.isEmpty())
        return {"missing", tr("Nothing useful answers at %1. Is the address right, and the server on?").arg(own), {}, {}, {}, false};
    const QString program = id == "ollama" ? "ollama" : id == "lmstudio" ? "lms" : "llama-server";
    const bool installed = !QStandardPaths::findExecutable(program).isEmpty()
        || (id == "lmstudio" && QFileInfo(QDir::homePath() + "/.lmstudio/bin/lms").isExecutable());
    if (!installed)
        return {"missing", tr("%1 isn't running, or isn't on this PC yet.").arg(nameOf(id)), {}, {}, {}, false};
    if (id == "llamacpp") {
        const double memory = videoMemory();
        const Suggestion good = suggestion(id, memory >= kLargeCard);
        const QString status = tr("%1 isn't running. This starts it with %2, which can see pictures and use tools. The first time "
                                  "that's a download of about %3 GB, for a graphics card with %4 GB or more.")
                                   .arg(nameOf(id), good.name, good.size, good.memory);
        return {"missing", memory > 0 ? status : status + ' ' + orLarger(id), good.command, {}, {}, false};
    }
    return {"missing", tr("%1 isn't running. Start it first.").arg(nameOf(id)),
            id == "ollama" ? "sudo systemctl start ollama" : "lms server start", {}, {}, false};
}

void Providers::Private::askOllama(const QString &base, const QString &key, const Told &told) {
    web->get(base + "/api/tags", JsonRequests::bearer(key), kLocalTimeout, [this, base, key, told](const JsonAnswer &answer) {
        if (!answer.ok() || !answer.body.contains("models")) {
            told(trouble(answer));
            return;
        }
        const QList<AiModel> all = ModelLists::ollama(answer.body);
        if (all.isEmpty()) {
            told(local("ollama", base, {}));
            return;
        }
        // What each can do is another question, all asked at the same time, and
        // never again for the same version of a model.
        auto able = std::make_shared<QSet<QString>>();
        auto left = std::make_shared<int>(all.size());
        auto one = [this, base, told, all, able, left](const AiModel &model, bool can) {
            if (can)
                *able << model.id;
            if (--*left > 0)
                return;
            QList<AiModel> models;
            for (const AiModel &candidate : all)
                if (able->contains(candidate.id))
                    models << candidate;
            told(local("ollama", base, models));
        };
        for (const AiModel &model : all) {
            if (abilities.contains(model.digest)) {
                one(model, abilities.value(model.digest));
                continue;
            }
            web->postJson(base + "/api/show", {{"model", model.id}}, JsonRequests::bearer(key), kLocalTimeout,
                          [this, model, one](const JsonAnswer &answer) {
                const bool can = ModelLists::canPress(answer.body);
                if (answer.ok() && !model.digest.isEmpty())
                    abilities.insert(model.digest, can);
                one(model, can);
            });
        }
    });
}

void Providers::Private::askLlamaCpp(const QString &base, const QString &key, const Told &told) {
    auto models = std::make_shared<std::optional<JsonAnswer>>(), props = std::make_shared<std::optional<JsonAnswer>>();
    auto both = [this, base, told, models, props] {
        if (!*models || !*props)
            return;
        const QJsonObject about = (*props)->body;
        if (!(*models)->ok() || !(*props)->ok()) {
            Found found = trouble(*(*props));
            if (found.state.isEmpty())
                found = trouble(*(*models));
            // The one that wants a key, for setKey().
            if (found.state == "key")
                found.address = base;
            told(found);
            return;
        }
        // The older port is popular: make sure this is llama.cpp and not
        // somebody's website.
        if (!(*models)->body.value("data").isArray()
            || !(about.contains("modalities") || about.contains("default_generation_settings") || about.contains("role"))) {
            told({});
            return;
        }
        told(local("llamacpp", base, ModelLists::llamaCpp((*models)->body, about)));
    };
    web->get(base + "/v1/models", JsonRequests::bearer(key), kLocalTimeout, [models, both](const JsonAnswer &answer) {
        *models = answer;
        both();
    });
    web->get(base + "/props", JsonRequests::bearer(key), kLocalTimeout, [props, both](const JsonAnswer &answer) {
        *props = answer;
        both();
    });
}

void Providers::Private::askLmStudio(const QString &base, const QString &key, const Told &told) {
    web->get(base + "/api/v1/models", JsonRequests::bearer(key), kLocalTimeout, [this, base, key, told](const JsonAnswer &answer) {
        if (answer.ok() && answer.body.value("models").isArray()) {
            told(local("lmstudio", base, ModelLists::lmStudio(answer.body)));
            return;
        }
        if (answer.status == 0 || answer.status == 401 || answer.status == 403) {
            told(trouble(answer));
            return;
        }
        // An older one doesn't know that page, and says so with any status, even 200.
        web->get(base + "/api/v0/models", JsonRequests::bearer(key), kLocalTimeout, [this, base, told](const JsonAnswer &answer) {
            if (answer.ok() && answer.body.value("data").isArray())
                told(local("lmstudio", base, ModelLists::lmStudioOlder(answer.body)));
            else
                told(trouble(answer));
        });
    });
}

void Providers::Private::askCustom(const QString &base, const QString &key, const Told &told) {
    web->get(base + "/models", JsonRequests::bearer(key), kHostedTimeout, [base, told](const JsonAnswer &answer) {
        if (answer.ok() && answer.body.value("data").isArray()) {
            Found found{"ready", tr("Ready."), {}, base, ModelLists::openAiCompatible(answer.body), true};
            if (found.models.isEmpty()) {
                found.state = "model";
                found.status = tr("This server has no model that can see pictures and use tools.");
            }
            told(found);
        } else if (answer.status == 404 || answer.status == 405) {
            told({"ready", tr("This server doesn't say which models it has."), {}, base, {}, false});
        } else {
            told(trouble(answer));
        }
    });
}

// Omarchy keeps what it runs in files beside its own panel, always up to date,
// so there is nothing to ask over the network.
Found Providers::Private::omarchy() {
    const QString folder = places.omarchyState;
    const QJsonObject status = readJson(folder + "/status.json");
    if (!status.contains("models"))
        return {"missing", tr("This PC has no “omarchy models”. It comes with a newer Omarchy."), {}, {}, {}, false};

    static const QRegularExpression valid("^[a-z0-9][a-z0-9._-]*$");
    QList<AiModel> running;
    QString stopped, stoppedName;
    bool blind = false, starting = false;
    const QJsonObject models = status.value("models").toObject();
    for (auto it = models.begin(); it != models.end(); ++it) {
        const QJsonObject model = it.value().toObject();
        const QString unit = model.value("unit").toString(), address = model.value("endpoint").toString();
        if (!valid.match(it.key()).hasMatch() || model.value("kind").toString("text") != "text" || unit == "installing"
            || unit == "removing")
            continue;
        const QJsonArray takes = readJson(folder + "/models/" + it.key() + ".json").value("recipe").toObject()
                                     .value("input").toArray();
        if (!takes.contains("image")) {
            blind = true;
            continue;
        }
        const QString name = model.value("name").toString(it.key());
        if (unit == "active" && reachOf(address) == Reach::ThisPc) {
            running << AiModel{it.key(), name, {}, 0, true, {}, address};
        } else if (unit == "activating") {
            starting = true;
        } else {
            stopped = it.key();
            stoppedName = name;
        }
    }
    if (!running.isEmpty()) {
        QFile key(places.omarchyKey);
        keys.insert("omarchy", key.open(QIODevice::ReadOnly) ? QString::fromUtf8(key.readAll()).trimmed() : QString());
        return {"ready", tr("Ready."), {}, {}, running, true};
    }
    if (starting)
        return {"missing", tr("The model is still starting. Try again in a moment."), {}, {}, {}, false};
    if (!stopped.isEmpty())
        return {"missing", tr("%1 isn't running. Start it first.").arg(stoppedName), "omarchy models start " + stopped, {}, {}, false};

    QFile list(folder + "/list.json");
    if (list.open(QIODevice::ReadOnly)) {
        for (const QJsonValue &value : QJsonDocument::fromJson(list.readAll()).array()) {
            const QJsonObject recipe = value.toObject();
            if (recipe.value("best").toBool() && recipe.value("kind").toString() == "text")
                return {"model", tr("Omarchy can set up %1 on this PC. It's a large download.").arg(recipe.value("name").toString()),
                        "omarchy models use best text", {}, {}, false};
        }
    }
    return {"model", blind ? tr("The model Omarchy set up can't see pictures.")
                           : tr("Omarchy has no model yet that runs on this PC."), {}, {}, {}, false};
}

void Providers::Private::lookHosted(const QString &id, int round, const QString &key) {
    QUrl url;
    JsonRequests::Headers headers = JsonRequests::bearer(key);
    if (id == "openai") {
        url = places.openAi + "/models";
    } else if (id == "anthropic") {
        url = places.anthropic + "/v1/models?limit=1000";
        headers << qMakePair(QByteArray("anthropic-version"), QByteArray("2026-10-21"));
    } else if (id == "gemini") {
        url = places.gemini + "/models";
    } else if (id == "mistral") {
        url = places.mistral + "/models";
    } else {
        // The public list would accept any key. This one is only what this key may use.
        url = places.openRouter + "/models/user";
    }
    web->get(url, headers, kHostedTimeout, [this, id, round](const JsonAnswer &answer) {
        const QString name = nameOf(id);
        if (answer.ok() && answer.body.value("data").isArray()) {
            QList<AiModel> models = id == "openai" ? ModelLists::openAi(answer.body)
                : id == "anthropic" ? ModelLists::anthropic(answer.body)
                : id == "gemini" ? ModelLists::gemini(answer.body)
                : id == "mistral" ? ModelLists::mistral(answer.body) : ModelLists::openRouter(answer.body);
            ModelLists::sortByTaste(models, tasteOf(id));
            if (models.isEmpty())
                finish(id, round, {"model", tr("%1 offers no model with this key that can see pictures and use tools.").arg(name),
                                   {}, {}, {}, true});
            else
                finish(id, round, {"ready", tr("Ready."), {}, {}, models, true});
        } else if (answer.status == 401 || answer.status == 403 || answer.status == 400) {
            // Google calls a wrong key a bad request.
            finish(id, round, {"key", tr("%1 doesn't accept this key. Check it, or make a new one.").arg(name), {}, {}, {}, false});
        } else {
            // The key may be fine. Whether it works shows with the first request.
            finish(id, round, {"ready", answer.status == 429 ? tr("%1 gets too many requests with this key. Wait a moment.").arg(name)
                                                             : tr("%1 can't be reached right now.").arg(name), {}, {}, {}, false});
        }
    });
}

void Providers::Private::lookChatGpt(int round, bool again) {
    chatGpt->token([this, round, again](const QString &token, const QString &error) {
        if (entry("chatgpt")->round != round)
            return;
        if (token.isEmpty()) {
            // Not signed in anymore, or the keyring stayed locked; or OpenAI
            // can't be reached, which is over soon.
            const bool in = chatGpt->signedIn() && chatGpt->loaded();
            finish("chatgpt", round, {in ? "ready" : "signin", error, {}, {}, {}, false});
            return;
        }
        web->get(places.openAi + "/models", JsonRequests::bearer(token), kHostedTimeout,
                 [this, round, again, token](const JsonAnswer &answer) {
            if (entry("chatgpt")->round != round)
                return;
            // A new token may do where this one doesn't, without a new sign-in.
            if (answer.status == 401 && !again) {
                chatGpt->refused(token);
                lookChatGpt(round, true);
                return;
            }
            if (answer.ok() && answer.body.value("models").isArray())
                finish("chatgpt", round, {"ready", tr("Using ChatGPT plan"), {}, {}, ModelLists::chatGpt(answer.body), true});
            else if (answer.status == 401)
                finish("chatgpt", round, {"signin", tr("OpenAI doesn't accept your sign-in anymore. Sign in again."), {}, {}, {}, false});
            else if (answer.status == 403)
                finish("chatgpt", round, {"signin", tr("Your ChatGPT plan can't be used in Omargo. Try another account, or a key."),
                                          {}, {}, {}, false});
            else
                finish("chatgpt", round, {"ready", tr("%1 can't be reached right now.").arg("OpenAI"), {}, {}, {}, false});
        });
    });
}

void Providers::Private::lookCodex(int round) {
    // Codex is a program of its own and can hang.
    QTimer::singleShot(kHostedTimeout, q, [this, round] {
        if (entry("codex")->round == round && entry("codex")->busy)
            finish("codex", round, {"missing", tr("Codex doesn't answer. Try again."), {}, {}, {}, false});
    });
    places.codexAccount(q, [this, round](bool installed, bool signedIn, const QString &plan) {
        if (entry("codex")->round != round)
            return;
        if (!installed) {
            finish("codex", round, {"missing", tr("Codex isn't on this PC yet."), {}, {}, {}, false});
            return;
        }
        if (!signedIn) {
            finish("codex", round, {"signin", tr("Codex isn't signed in. Do that in a terminal first."), "codex login", {}, {}, false});
            return;
        }
        const QString status = plan.isEmpty() ? tr("Signed in through Codex.")
                                              : tr("Signed in through Codex, with your %1 plan.").arg(plan);
        places.codexModels(q, [this, round, status](const QList<CodexEngine::Model> &all) {
            QList<AiModel> models;
            for (const CodexEngine::Model &model : all) {
                if (!model.pictures)
                    continue;
                const AiModel found{model.id, model.name.isEmpty() ? model.id : model.name, model.note, 0, false, {}, {}, model.fast, model.hears};
                if (model.isDefault)
                    models.prepend(found);
                else
                    models << found;
            }
            if (models.isEmpty())
                finish("codex", round, {"model", tr("Codex has no model that can see pictures."), {}, {}, {}, true});
            else
                finish("codex", round, {"ready", status, {}, {}, models, true});
        });
    });
}

// In bytes; 0 when it isn't known. From files that are there anyway, since a
// program that asks the graphics card can wake it from its sleep.
double Providers::Private::videoMemory() const {
    const double omarchy = readJson(places.omarchyState + "/status.json").value("vram_total_gib").toDouble();
    if (omarchy > 0)
        return omarchy * (1 << 30);
    double most = 0;
    bool unknown = false;
    const QDir cards(places.graphicsCards);
    for (const QString &card : cards.entryList({"card*"}, QDir::Dirs)) {
        // "card1-DP-1" is where a screen is plugged in.
        if (card.contains('-'))
            continue;
        QFile file(cards.filePath(card + "/device/mem_info_vram_total"));
        if (file.open(QIODevice::ReadOnly))
            most = qMax(most, file.readAll().trimmed().toDouble());
        else
            unknown = true;
    }
    // A processor's own graphics say how little they have, and the NVIDIA card
    // next to them says nothing.
    return unknown && most < kLargeCard ? 0 : most;
}

void Providers::Private::dropModels(Entry &entry) {
    entry.models.clear();
    entry.listed = false;
    entry.automatic.clear();
    entry.address.clear();
}

void Providers::Private::forgetKey(const QString &id) {
    ++keyChanges[id];
    savingKey.remove(id);
    keys.remove(id);
    settings->setProviderOption(id, "key", "");
    if (secrets)
        secrets->remove(id);
}

void Providers::Private::saveKey(const QString &id, const QString &key, const std::function<void(bool, const QString &)> &told) {
    Entry *entry = this->entry(id);
    if (!secrets)
        return;
    auto refuse = [this, id, told](const QString &why) {
        // OpenRouter gives a key to who signs in, so there that is the way to try again.
        const char *state = id == "openrouter" && !keySaved(id) ? "signin" : "key";
        finish(id, ++this->entry(id)->round, {state, why, {}, {}, {}, false});
        if (told)
            told(false, why);
    };
    // Anything else can't be part of a request, and is a slip of the clipboard.
    static const QRegularExpression valid("^[\\x21-\\x7e]+$");
    if (!valid.match(key).hasMatch()) {
        refuse(tr("That doesn't look like a key. Copy it once more."));
        return;
    }
    // llama.cpp is looked for in two places. The key is for the one that asked
    // for it, so whatever is at the other isn't asked anything anymore.
    if (id == "llamacpp" && !entry->address.isEmpty() && settings->providerOption(id, "address").isEmpty())
        settings->setProviderOption(id, "address", entry->address);
    const int change = ++keyChanges[id];
    savingKey.insert(id);
    ++entry->round;
    entry->state = "checking";
    entry->busy = true;
    emit q->changed();
    secrets->set(id, key, [this, id, change, key, refuse, told, guard = QPointer<Providers>(q)](bool ok, const QString &error) {
        if (!guard || keyChanges.value(id) != change)
            return;
        savingKey.remove(id);
        if (!ok) {
            refuse(error);
            return;
        }
        keys.insert(id, key);
        settings->setProviderOption(id, "key", "saved");
        look(id, true);
        if (told)
            told(true, {});
    });
}

ProviderPlaces::Recipe Providers::Private::recipe(const Entry &entry) const {
    ProviderPlaces::Recipe recipe;
    recipe.provider = entry.id;
    recipe.model = chosen(entry);
    recipe.key = keys.value(entry.id);
    if (entry.id == "omarchy") {
        for (const AiModel &model : entry.models)
            if (model.id == recipe.model)
                recipe.address = model.address;
        recipe.local = true;
    } else if (isKind(entry.id, "local")) {
        recipe.address = addressOf(entry) + (entry.id == "custom" ? "" : "/v1");
        recipe.local = reachOf(recipe.address) != Reach::Internet;
    } else if (entry.id == "chatgpt") {
        recipe.address = places.openAi;
        recipe.session = chatGpt->session();
    } else if (entry.id != "codex") {
        recipe.address = entry.id == "openai" ? places.openAi : entry.id == "anthropic" ? places.anthropic
            : entry.id == "gemini" ? places.gemini : entry.id == "mistral" ? places.mistral : places.openRouter;
    }
    recipe.fast = canBeFast(entry) && settings->providerOption(entry.id, "fast") == "yes";
    recipe.hears = hears(entry);
    return recipe;
}

bool Providers::Private::hears(const Entry &entry) const {
    const QString model = chosen(entry);
    return std::any_of(entry.models.cbegin(), entry.models.cend(), [&](const AiModel &one) { return one.id == model && one.hears; });
}

// Only with a plan: on a key, fast mode is billed at twice the price.
bool Providers::Private::canBeFast(const Entry &entry) const {
    const QString model = chosen(entry);
    return isKind(entry.id, "subscription")
        && std::any_of(entry.models.cbegin(), entry.models.cend(), [&](const AiModel &one) { return one.id == model && one.fast; });
}

bool Providers::Private::ready(const Entry &entry, QString *why) const {
    const Found now = shown(entry);
    QString reason;
    if (now.state != "ready")
        reason = now.state == "checking" ? tr("Omargo is still looking for %1. Try again in a moment.").arg(nameOf(entry.id))
                                         : now.status;
    else if (keySaved(entry.id) && !keys.contains(entry.id))
        reason = tr("Omargo is still reading your key. Try again in a moment.");
    if (why)
        *why = reason;
    return reason.isEmpty();
}

Engine *Providers::Private::build(const ProviderPlaces::Recipe &recipe) {
    if (places.engine)
        return places.engine(recipe);
    const QUrl address(recipe.address);
    if (recipe.provider == "chatgpt")
        return new ResponsesEngine({address, recipe.model, true, recipe.fast},
                                   [login = QPointer<ChatGptLogin>(chatGpt)](
                                       std::function<void(const QString &, const QString &)> done) {
                                       if (login)
                                           login->token(done);
                                   }, q,
                                   [login = QPointer<ChatGptLogin>(chatGpt)](const QString &token) {
                                       if (login)
                                           login->refused(token);
                                   });
    if (recipe.provider == "openai")
        return new ResponsesEngine({address, recipe.model, false},
                                   [key = recipe.key](std::function<void(const QString &, const QString &)> done) {
                                       done(key, {});
                                   }, q);
    if (recipe.provider == "anthropic")
        return new AnthropicEngine({address, recipe.model, recipe.key}, q);
    if (recipe.provider == "codex")
        return new CodexEngine({places.codex, recipe.model, recipe.fast, recipe.hears}, q);
    return new ChatEngine({address, recipe.model, recipe.key, recipe.provider, recipe.local}, q);
}

// Drops the engine when it isn't what the user wants anymore, and says when
// there is one to be had. A server that is off for a moment is neither: its
// engine keeps the conversation.
void Providers::Private::settle() {
    const Entry *now = entry(settings->provider());
    const ProviderPlaces::Recipe wanted = now ? recipe(*now) : ProviderPlaces::Recipe();
    const bool able = now && ready(*now, nullptr);
    if (engine && made != wanted) {
        Engine *old = std::exchange(engine, nullptr);
        announced = able ? std::optional(wanted) : std::nullopt;
        emit q->engineChanged();
        old->deleteLater();
    } else if (!engine && able && announced != wanted) {
        announced = wanted;
        emit q->engineChanged();
    }
}

void Providers::Private::runTest(const QString &id) {
    QString why;
    const Entry &entry = *this->entry(id);
    if (!ready(entry, &why)) {
        emit q->tested(id, false, why);
        return;
    }
    // An engine of its own, so the conversation that is going on isn't disturbed.
    auto *test = new PressTest(build(recipe(entry)), q);
    tests.insert(id, test);
    QObject::connect(test, &PressTest::finished, q, [this, id, test](bool ok, const QString &message) {
        tests.remove(id);
        test->deleteLater();
        emit q->tested(id, ok, message);
    });
    test->start();
}

Providers::Providers(Settings *settings, Secrets *secrets, QObject *parent)
    : Providers(settings, secrets, ProviderPlaces(), parent) {}

Providers::Providers(Settings *settings, Secrets *secrets, const ProviderPlaces &places, QObject *parent)
    : QObject(parent), d(new Private{}), m_settings(settings), m_secrets(secrets) {
    d->q = this;
    d->settings = settings;
    d->secrets = secrets;
    d->places = places;
    if (d->places.omarchyState.isEmpty())
        d->places.omarchyState = QDir::homePath() + "/.local/state/omarchy/agent-local";
    if (d->places.omarchyKey.isEmpty())
        d->places.omarchyKey = QDir::homePath() + "/.config/omarchy/agent-local/key";
    if (!d->places.codexAccount)
        d->places.codexAccount = [program = places.codex](QObject *context, auto done) {
            CodexEngine::account(program, context, done);
        };
    if (!d->places.codexModels)
        d->places.codexModels = [program = places.codex](QObject *context, auto done) {
            CodexEngine::models(program, context, done);
        };
    d->web = new JsonRequests(this);
    d->chatGpt = new ChatGptLogin(settings, secrets, places.chatGpt, this);
    d->openRouter = new OpenRouterLogin(places.openRouterLogin, this);
    d->inUse = settings->provider();
    for (const Kind &kind : kKinds) {
        Entry entry;
        entry.id = kind.id;
        d->entries << entry;
    }

    connect(settings, &Settings::changed, this, [this] {
        const QString id = d->settings->provider();
        if (id != d->inUse) {
            d->inUse = id;
            d->look(id, true);
            emit changed();
        }
        d->settle();
    });
    connect(d->chatGpt, &ChatGptLogin::changed, this, [this] {
        Entry &entry = *d->entry("chatgpt");
        if (d->chatGpt->signedIn()) {
            emit changed();
        } else if (entry.state != "signin" || !d->chatGpt->note().isEmpty()) {
            d->dropModels(entry);
            d->look("chatgpt", false);
        }
    });
    connect(d->chatGpt, &ChatGptLogin::finished, this, [this](bool ok, const QString &message) {
        if (ok) {
            d->dropModels(*d->entry("chatgpt"));
            d->look("chatgpt", true);
        }
        emit signInFinished("chatgpt", ok, message);
    });
    connect(d->openRouter, &OpenRouterLogin::finished, this, [this](const QString &key, const QString &problem) {
        if (key.isEmpty()) {
            emit signInFinished("openrouter", false, problem);
            return;
        }
        d->saveKey("openrouter", key, [this](bool ok, const QString &error) {
            emit signInFinished("openrouter", ok, ok ? tr("You're signed in to OpenRouter.") : error);
        });
    });
}

Providers::~Providers() {
    // Their engines may still call back into what is about to go.
    qDeleteAll(d->tests);
    delete d->engine;
    delete d->chatGpt;
    delete d->openRouter;
    delete d->web;
    delete d;
}

QVariantList Providers::list() const {
    QVariantList list;
    for (const Entry &entry : std::as_const(d->entries))
        list << d->map(entry);
    return list;
}

QVariantMap Providers::find(const QString &id) const {
    const Entry *entry = d->entry(id);
    return entry ? d->map(*entry) : QVariantMap();
}

void Providers::refresh() {
    for (const Kind &kind : kKinds)
        d->look(kind.id, m_settings->provider() == QLatin1String(kind.id));
}

void Providers::refreshOne(const QString &id) { d->look(id, true); }

void Providers::choose(const QString &id) {
    if (!d->entry(id))
        return;
    if (id == m_settings->provider())
        d->look(id, true);
    else
        m_settings->setProvider(id);
}

void Providers::setModel(const QString &id, const QString &model) {
    if (!d->entry(id))
        return;
    m_settings->setProviderOption(id, "model", model);
    emit changed();
}

void Providers::setFast(const QString &id, bool fast) {
    if (!d->entry(id))
        return;
    m_settings->setProviderOption(id, "fast", fast ? "yes" : "");
    emit changed();
}

void Providers::setAddress(const QString &id, const QString &address) {
    Entry *entry = d->entry(id);
    if (!entry || !kindOf(id)->addressable)
        return;
    const QString before = d->addressOf(*entry);
    const QString next = address.trimmed().isEmpty() ? QString() : tidied(id, address);
    if (next.isEmpty() && !address.trimmed().isEmpty()) {
        d->finish(id, ++entry->round, {"missing", tr("That isn't an address. It looks like %1.").arg("http://192.168.1.20:8080/v1"),
                                       {}, {}, {}, false});
        return;
    }
    if (next == m_settings->providerOption(id, "address")) {
        d->look(id, true);
        return;
    }
    d->dropModels(*entry);
    entry->state = "checking";
    // A key is for the server it was given for. Another one never gets to see it.
    const QUrl from(before), to(next);
    if (from.scheme() != to.scheme() || from.host() != to.host() || from.port() != to.port()) {
        if (!before.isEmpty() && (d->keySaved(id) || d->savingKey.contains(id)))
            d->forgetKey(id);
        // Neither is what the user agreed to: that was about the other server.
        m_settings->setConsented(id, false);
    }
    m_settings->setProviderOption(id, "address", next);
    d->look(id, true);
    emit changed();
}

void Providers::setKey(const QString &id, const QString &key) {
    if (!d->entry(id) || !d->takesKey(id))
        return;
    if (key.trimmed().isEmpty())
        removeKey(id);
    else
        d->saveKey(id, key.trimmed(), {});
}

void Providers::removeKey(const QString &id) {
    Entry *entry = d->entry(id);
    if (!entry || !d->takesKey(id))
        return;
    d->forgetKey(id);
    d->dropModels(*entry);
    entry->state = "checking";
    d->look(id, true);
    emit changed();
    d->settle();
}

void Providers::signIn(const QString &id) {
    cancelSignIn();
    if (id == "chatgpt")
        d->chatGpt->signIn();
    else if (id == "openrouter")
        d->openRouter->signIn();
    else
        emit signInFinished(id, false, id == "codex" ? tr("Run “codex login” in a terminal to sign in.")
                                                     : tr("There is nothing to sign in to here."));
}

void Providers::cancelSignIn() {
    d->chatGpt->cancel();
    d->openRouter->cancel();
}

void Providers::signOut(const QString &id) {
    if (id == "chatgpt")
        d->chatGpt->signOut();
    else
        removeKey(id);
}

void Providers::test(const QString &id) {
    Entry *entry = d->entry(id);
    if (!entry || d->tests.contains(id))
        return;
    if (d->ready(*entry, nullptr)) {
        d->runTest(id);
        return;
    }
    entry->waiting << [this, id] {
        if (!d->tests.contains(id))
            d->runTest(id);
    };
    // A look that left the key in the keyring isn't enough for this.
    if (!entry->busy || (d->keySaved(id) && !d->keys.contains(id)))
        d->look(id, true);
}

Engine *Providers::engine(QString *why) {
    if (why)
        why->clear();
    const Entry *entry = d->entry(m_settings->provider());
    if (!entry) {
        if (why)
            *why = tr("Pick an AI in Settings first.");
        return nullptr;
    }
    if (!d->ready(*entry, why)) {
        // It may be better by now, so the next try can work.
        if (!entry->busy)
            d->look(entry->id, true);
        return nullptr;
    }
    const ProviderPlaces::Recipe wanted = d->recipe(*entry);
    if (d->engine && d->made != wanted)
        std::exchange(d->engine, nullptr)->deleteLater();
    if (!d->engine) {
        d->made = wanted;
        d->announced = wanted;
        d->engine = d->build(wanted);
    }
    return d->engine;
}
