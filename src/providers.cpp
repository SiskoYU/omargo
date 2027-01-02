#include "providers.h"

#include <QDate>
#include <QDir>
#include <QElapsedTimer>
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

#include "acpengine.h"
#include "anthropicengine.h"
#include "bestsettings.h"
#include "chatengine.h"
#include "claudeengine.h"
#include "codexengine.h"
#include "modellists.h"
#include "modelloader.h"
#include "modeltrial.h"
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
    {"claudecode", "subscription", "https://code.claude.com/docs/en/setup", false},
    {"antigravity", "subscription", "https://antigravity.google", false},
    {"grok", "subscription", "https://docs.grok.com/build/overview", false},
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

// One that is used through a program of its maker, signed in with a plan.
struct Program {
    const char *id;
    const char *maker;
    const char *signIn; // For in a terminal.
    bool keeps; // Writes down what is said on this PC.
};
const Program kPrograms[] = {
    {"codex", "OpenAI", "codex login", false},
    {"claudecode", "Anthropic", "claude auth login", false},
    {"antigravity", "Google", "agy", true},
    {"grok", "xAI", "grok login", true},
};

const Program *programOf(const QString &id) {
    for (const Program &program : kPrograms)
        if (id == QLatin1String(program.id))
            return &program;
    return nullptr;
}

// Which of a service's models to start with: quick ones that see well first,
// then the ones that think longer.
QStringList tasteOf(const QString &id) {
    // A plan is paid for already, so there it is the smartest: the quick ones fail more often.
    if (id == "chatgpt" || id == "codex")
        return {"^gpt-[\\d.]+-astra$", "^gpt-[\\d.]+-sol$", "^gpt-[\\d.]+-terra$", "^gpt-[\\d.]+-luna$"};
    // The programs have names of their own for them. Without any of these it is the
    // one that the program itself would take.
    if (id == "claudecode")
        return {"^sonnet$", "^claude-sonnet-"};
    if (id == "antigravity")
        return {"^gemini-helium$", "^gemini-helium-medium$", "^gemini-helium-"};
    if (id == "grok")
        return {"^grok-[\\d.]+-(build-)?fast$"};
    if (id == "openai")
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
    if (id == "chatgpt")
        return "gpt-6.3-astra";
    if (id == "openai")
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
    // LM Studio's own API, which Omargo finds from where the server begins.
    static const QRegularExpression own("/api/v[01](/chat)?$");
    if (id == "lmstudio")
        path.remove(own);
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
    // What this look says about the model, when that is something else than that it
    // is in the list: "saved", "limited" or "unsure", as in proof.
    QString proof = {};
    QList<AiModel> leftOut = {}; // Those it has as well, that can't do the work.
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
    QList<AiModel> models, leftOut;
    bool listed = false;
    QString proof; // As the last look or request had it; proof() says what the user reads.
    // The model used while the user hasn't picked one. It stays the same while
    // it is there, so that a new one in the list doesn't end a conversation.
    QString automatic;
    QString instead; // Of a copy: as if the user had chosen this model.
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
    struct Ability {
        QString lacks; // As in AiModel.
        bool search = false, direct = false;
        int most = 0; // Tokens, or 0 when Ollama didn't say.
    };
    QHash<QString, Ability> abilities; // Of Ollama's models, by digest: these never change.
    // Which version of a model Ollama had last, by server and name.
    QHash<QString, QString> versions;
    QElapsedTimer sinceVersions;
    // What Ollama says about one model at this moment.
    struct Standing {
        bool known = false; // It said so.
        bool off = false; // Nobody is there to say anything, or to be sent anything.
        bool here = false; // The model is there, and runs on that PC itself.
        QString version;
    };
    // Those going on, each with what it was made from.
    QHash<QString, std::pair<PressTest *, ProviderPlaces::Recipe>> tests;
    QString benched; // The one on this PC of which bench() has a model at work.
    QHash<QString, std::pair<ModelTrial *, ProviderPlaces::Recipe>> trials;
    QHash<QString, std::pair<BestSettings *, ProviderPlaces::Recipe>> searches;
    // Why the last search stopped, by provider.
    QHash<QString, QString> searchNotes;
    // Looks whether the user asks something of Omargo while a search is going on, and
    // since when that is over.
    QTimer *minding = nullptr;
    QElapsedTimer sinceBusy;
    // Has the model ready again after a search. Only the last one that wants that
    // gets it, and nobody does once there is another search.
    JsonRequests *leaving = nullptr;
    int leaves = 0;
    // How the last one of each model went or is going, by server and name.
    struct Comparison {
        bool running = false;
        QVariantList scores;
        QString message;
    };
    QHash<QString, Comparison> comparisons;
    // Waits for the end of a turn that has another model than the user wants by now.
    QTimer *ending = nullptr;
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
    QString privacyOf(const QString &id, const QString &address) const;
    static bool isPreview(const QString &id) { return !QStringList{"ollama", "llamacpp", "lmstudio", "custom", "chatgpt", "codex", "claudecode", "antigravity", "grok"}.contains(id); }

    QString addressOf(const Entry &entry) const;
    QString serviceOf(const Entry &entry) const;
    QString chosen(const Entry &entry) const;
    QString modelName(const Entry &entry) const;
    // A server that was found, but has no list. It works all the same, as long
    // as the user knows a name.
    static bool byName(const Entry &entry) {
        return entry.id == "custom" && entry.state == "ready" && !entry.listed && !entry.address.isEmpty();
    }
    Found shown(const Entry &entry) const;
    QString proof(const Entry &entry) const;
    QString testedOn(const Entry &entry, const QString &how = "on") const;
    static QJsonObject testRecord(const ProviderPlaces::Recipe &of, bool good);
    void keepTest(const ProviderPlaces::Recipe &of, bool good);
    void learn(const QString &id, const QString &proof);
    QVariantMap map(const Entry &entry) const;

    bool takesKey(const QString &id) const { return !isKind(id, "subscription") && id != "omarchy" && kindOf(id); }
    bool keySaved(const QString &id) const { return settings->providerOption(id, "key") == "saved"; }
    void withKey(const QString &id, const std::function<void(const QString &)> &done);

    void look(const QString &id, bool mayAskKeyring);
    void finish(const QString &id, int round, const Found &found);
    void lookLocal(const QString &id, int round, const QString &key);
    bool canBegin(const QString &id, const Found &found) const;
    void ask(const QString &id, const QString &base, const QString &key, const Told &told);
    void askOllama(const QString &base, const QString &key, const Told &told);
    void askVersion(const QString &address, const QString &model, const std::function<void(const Standing &now)> &done);
    void saw(const QString &address, const QString &model, const Standing &now);
    void makeSure(const QString &address, const QString &model, const std::function<void(const QString &problem)> &done);
    void checkVersion(const Entry &entry);
    const AiModel *leftOut(const Entry &entry) const;
    static QString whyNot(const AiModel &model);
    QStringList aboutLeftOut(const Entry &entry) const;
    static QString notThere(const QString &model) { return tr("%1 isn't there right now. Pick another model, or bring it back.").arg(model); }
    void askLlamaCpp(const QString &base, const QString &key, const Told &told);
    void askLmStudio(const QString &base, const QString &key, const Told &told);
    void askCustom(const QString &base, const QString &key, const Told &told);
    void lookHosted(const QString &id, int round, const QString &key);
    void lookChatGpt(int round, bool again = false);
    void lookCodex(int round);
    void lookProgram(const QString &id, int round, bool chosen);
    Found omarchy();
    Found absent(const QString &id) const;
    Found local(const QString &id, const QString &base, QList<AiModel> models) const;
    static Suggestion suggestion(const QString &id, bool large);
    static QString orLarger(const QString &id);
    static Found trouble(const JsonAnswer &answer);
    static bool isLimit(const JsonAnswer &answer) { return answer.status == 429 || answer.status == 402; }
    void knock(const QString &address, const std::function<void(bool)> &done);

    double videoMemory() const;
    QString howToGetOllama() const;
    void saveKey(const QString &id, const QString &key, const std::function<void(bool ok, const QString &error)> &told);
    void forgetKey(const QString &id);
    void dropModels(Entry &entry);

    ProviderPlaces::Recipe recipe(const Entry &entry) const;
    bool canBeFast(const Entry &entry) const;
    static QString versionKey(const QString &address, const QString &model) { return LocalProfile::endpoint(address) + '\n' + model; }
    static QString comparisonKey(const QString &id, const QString &address, const QString &model) { return id + '\n' + versionKey(address, model); }
    QString version(const Entry &entry) const;
    // Where Settings keeps what is about this model on this server.
    QString placeOf(const Entry &entry) const { return LocalProfile::endpoint(serviceOf(entry)); }
    // How a model on a local server is asked to work. As long as that is up to
    // Omargo, it is what a search found on this PC, or else what ships with Omargo,
    // or else the standard settings. Otherwise it is the user's own.
    QJsonObject kept(const Entry &entry, const char *option) const { return settings->modelOption(entry.id, placeOf(entry), chosen(entry), option); }
    bool isAutomatic(const Entry &entry) const;
    FoundSettings found(const Entry &entry) const { return FoundSettings::from(kept(entry, "found")); }
    LocalProfile best(const Entry &entry) const;
    LocalProfile profile(const Entry &entry) const;
    void setOwn(const Entry &entry, const LocalProfile &profile, bool startAfresh = false, const Calibration &known = {});
    // Why the model of one server has to wait for that of another, or nothing.
    QString elsewhere(const Entry &entry) const;
    // Without what this version of the model can't do.
    LocalProfile able(const Entry &entry, LocalProfile profile) const;
    LocalProfile inEffect(const Entry &entry) const { return able(entry, profile(entry)); }
    // Pressing at a place is for who has shown to be good at it, once it is asked to
    // work in another way than the standard one.
    static bool hasToShow(const LocalProfile &profile) { return profile.compact || profile.normalized; }
    // What is known of that for these settings: from a search, or from a comparison.
    Calibration tried(const Entry &entry, const LocalProfile &profile) const;
    bool mayPoint(const Entry &entry, const LocalProfile &profile) const;
    // What the settings in use are compared with: "best", which is what Omargo would
    // choose, "usual" for the standard ones, or nothing when they are all the same.
    QString against(const Entry &entry) const;
    ModelLoader *loader(const Entry &entry);
    QVariantMap search(const Entry &entry) const;
    void endSearch(const QString &id, const QString &why);
    void leaveModel(const QString &id, const ProviderPlaces::Recipe &of);
    void stopLeaving();
    bool isLocalBusy() const { return engine && engine->busy() && isKind(made.provider, "local"); }
    void keepFound(const QString &id, const ProviderPlaces::Recipe &of, const BestSettings::Result &result);
    void mind();
    void tellComparison(const ProviderPlaces::Recipe &of, const QVariantList &scores, bool over, const QString &message);
    QVariantMap tuning(const Entry &entry) const;
    QVariantMap comparison(const Entry &entry) const;
    void dropTests();
    bool hears(const Entry &entry) const;
    bool ready(const Entry &entry, QString *why) const;
    Engine *build(const ProviderPlaces::Recipe &recipe);
    bool goesOn(const ProviderPlaces::Recipe &wanted, bool able);
    void settle();
    void runTest(const QString &id);
    void listen(Engine *engine, const QString &id, Qt::ConnectionType when);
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
    if (id == "claudecode")
        return "Claude Code";
    if (id == "antigravity")
        return "Antigravity";
    if (id == "grok")
        return "Grok";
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
        return tr("A server that speaks OpenAI's Chat Completions, with pictures and tools. It can be on this PC or somewhere else.");
    if (id == "chatgpt")
        return tr("Uses the ChatGPT plan you already have. Nothing to install: you sign in with your browser.");
    if (id == "codex")
        return tr("Uses the same ChatGPT plan, through the Codex program on this PC. With it the AI can hear your voice itself, and answer with a voice of ChatGPT.");
    if (id == "claudecode")
        return tr("Uses the Claude plan you already have, through the Claude Code program on this PC.");
    if (id == "antigravity")
        return tr("Uses the Google AI plan you already have for Gemini, through the Antigravity program on this PC.");
    if (id == "grok")
        return tr("Uses the Grok plan you already have, through the Grok program on this PC.");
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

QString Providers::Private::privacyOf(const QString &id, const QString &address) const {
    if (id == "chatgpt" || id == "openai")
        return tr("Pictures of your screen go to OpenAI.");
    if (id == "codex")
        return settings->hearing() == "ai" ? tr("Pictures of your screen go to OpenAI, through Codex, and so does the sound of what you say to Omargo.")
                                           : tr("Pictures of your screen go to OpenAI, through Codex.");
    if (const Program *program = programOf(id))
        return tr("Pictures of your screen go to %1, through %2.").arg(program->maker, nameOf(id));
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

// Where its requests go.
QString Providers::Private::serviceOf(const Entry &entry) const {
    if (entry.id == "omarchy") {
        const QString model = chosen(entry);
        for (const AiModel &one : entry.models)
            if (one.id == model)
                return one.address;
        return {};
    }
    if (isKind(entry.id, "local")) {
        const QString address = addressOf(entry);
        return address + (entry.id == "custom" || address.isEmpty() ? "" : "/v1");
    }
    return programOf(entry.id) ? QString() : entry.id == "anthropic" ? places.anthropic : entry.id == "gemini" ? places.gemini
        : entry.id == "mistral" ? places.mistral : entry.id == "openrouter" ? places.openRouter : places.openAi;
}

QString Providers::Private::chosen(const Entry &entry) const {
    if (!entry.instead.isEmpty())
        return entry.instead;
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
    // Not looked up yet, and until then it is up to the program.
    if (model.isEmpty() && programOf(entry.id) && !entry.listed)
        return found;
    if (model.isEmpty())
        return {"model", byName(entry) ? tr("Fill in the name of the model to use.") : tr("Pick a model."), {}, {}, {}, false};
    if (!entry.listed)
        return found;
    for (const AiModel &candidate : entry.models)
        if (candidate.id == model)
            return found;
    // It may well be there, and be of no use.
    const AiModel *out = leftOut(entry);
    const QString why = !out ? notThere(model) : tr("%1 can't be used now: %2.").arg(model, whyNot(*out)) + (out->lacks == "unsaid" ? QString() : ' ' + tr("Pick another model."));
    return {"model", why, {}, {}, {}, false};
}

// The chosen model, when it is one of those that can't do the work.
const AiModel *Providers::Private::leftOut(const Entry &entry) const {
    const QString model = chosen(entry);
    const auto out = std::find_if(entry.leftOut.cbegin(), entry.leftOut.cend(), [&](const AiModel &one) { return one.id == model; });
    return out == entry.leftOut.cend() ? nullptr : &*out;
}

// What is really known about the chosen model. That is another matter than whether
// the user may go ahead, which is the state.
QString Providers::Private::proof(const Entry &entry) const {
    // A server without a list never says which models it has. There a test is all there is.
    if (entry.proof == "limited" || (entry.proof == "unsure" && !byName(entry)))
        return entry.proof;
    const QString state = shown(entry).state;
    if (state != "ready" && state != "checking")
        return {};
    if (!testedOn(entry).isEmpty())
        return "tested";
    if (!testedOn(entry, "failedOn").isEmpty())
        return "failed";
    if (state == "ready")
        return entry.proof;
    const bool saved = keySaved(entry.id) || !settings->providerOption(entry.id, "address").isEmpty() || (entry.id == "chatgpt" && chatGpt->signedIn());
    return saved ? "saved" : "";
}

// The day this very model passed the test, asked as it is now, or with "failedOn" the day it didn't.
QString Providers::Private::testedOn(const Entry &entry, const QString &how) const {
    const ProviderPlaces::Recipe now = recipe(entry);
    const QJsonObject kept = settings->modelOption(entry.id, placeOf(entry), now.model, "tested");
    const QString day = kept.value(how).toString();
    const bool same = kept.value("version").toString("0") == now.version && kept.value("fast").toBool() == now.fast
        && LocalProfile::from(kept.value("profile").toObject()) == LocalProfile::from(now.profile.kept());
    return same && QDate::fromString(day, Qt::ISODate).isValid() ? day : QString();
}

QJsonObject Providers::Private::testRecord(const ProviderPlaces::Recipe &of, bool good) {
    QJsonObject kept{{good ? "on" : "failedOn", QDate::currentDate().toString(Qt::ISODate)}};
    if (of.version != "0")
        kept["version"] = of.version;
    if (!of.profile.isUsual())
        kept["profile"] = of.profile.kept();
    if (of.fast)
        kept["fast"] = true;
    return kept;
}

void Providers::Private::keepTest(const ProviderPlaces::Recipe &of, bool good) {
    settings->setModelOption(of.provider, LocalProfile::endpoint(of.address), of.model, "tested", testRecord(of, good));
}

// A request says as much as a list does. About how much is left of a plan it is
// often the only one that says anything.
void Providers::Private::learn(const QString &id, const QString &proof) {
    Entry &entry = *this->entry(id);
    if (entry.state != "ready" || entry.proof == proof)
        return;
    entry.proof = proof;
    emit q->changed();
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
        models.prepend(QVariantMap{{"id", model}, {"name", model}, {"fits", false}, {"note", leftOut(entry) ? tr("Can't be used") : tr("Not there right now")}});

    const bool local = qstrcmp(kind.kind, "local") == 0;
    const QString known = proof(entry);
    return {{"id", entry.id},
            {"name", nameOf(entry.id)},
            {"kind", kind.kind},
            {"about", aboutOf(entry.id)},
            {"privacy", privacyOf(entry.id, entry.id == "omarchy" ? "http://127.0.0.1" : address)},
            {"leavesPc", !local || (entry.id != "omarchy" && reachOf(address) != Reach::ThisPc)},
            {"state", now.state},
            {"proof", known},
            {"testedOn", known.isEmpty() ? QString() : testedOn(entry)},
            {"failedOn", known == "failed" ? testedOn(entry, "failedOn") : QString()},
            {"preview", isPreview(entry.id)},
            {"hasKey", keySaved(entry.id)},
            {"status", now.status},
            {"address", kind.addressable ? address : QString()},
            {"addressable", kind.addressable},
            {"model", model},
            {"models", models},
            {"tests", local ? QString() : modelName(entry)}, // Which one a test is about, also when no list is in yet.
            {"byName", byName(entry)},
            {"link", kind.link},
            {"command", now.command},
            {"account", entry.id == "chatgpt" ? chatGpt->account() : QString()},
            {"hears", hears(entry)},
            {"maker", programOf(entry.id) ? programOf(entry.id)->maker : ""},
            {"keeps", programOf(entry.id) && programOf(entry.id)->keeps},
            {"canBeFast", canBeFast(entry)},
            {"fast", settings->providerOption(entry.id, "fast") == "yes"},
            {"leftOut", aboutLeftOut(entry)},
            {"tuning", tuning(entry)},
            {"search", search(entry)},
            {"comparison", comparison(entry)}};
}

// Only Ollama has a name for exactly this version of a model. Of the others it is
// how large the model is, if they say so: another one behind the same name is
// hardly ever as large. "0" is one that nothing is known about.
QString Providers::Private::version(const Entry &entry) const {
    const QString model = chosen(entry);
    if (entry.id == "ollama")
        return versions.value(versionKey(addressOf(entry), model));
    for (const AiModel &one : entry.models)
        if (one.id == model)
            return QString::number(one.size);
    return "0";
}

// One that was never asked about has Omargo choose, unless there are settings of
// before that was possible. Those that Omargo suggested then count as its own.
bool Providers::Private::isAutomatic(const Entry &entry) const {
    if (const QJsonObject said = kept(entry, "automatic"); !said.isEmpty())
        return said.value("on").toBool(true);
    const QJsonObject own = kept(entry, "profile");
    if (own.isEmpty())
        return true;
    LocalProfile before = LocalProfile::from(own);
    before.context = LocalProfile::large;
    // Steady answers came later, for a model that isn't asked for places from 0 to 1000.
    LocalProfile later = before;
    later.steady = later.steady || !later.normalized;
    const auto ships = LocalProfile::shipped(chosen(entry));
    return entry.id == "ollama" && (ships == before || ships == later);
}

// Every other server only has what Omargo itself does in another way.
LocalProfile Providers::Private::best(const Entry &entry) const {
    const FoundSettings found = this->found(entry);
    if (entry.id != "ollama")
        return found.isThere() ? found.profile.elsewhere() : LocalProfile();
    return found.isThere() ? found.profile : LocalProfile::shipped(chosen(entry)).value_or(LocalProfile());
}

LocalProfile Providers::Private::profile(const Entry &entry) const {
    if (!isKind(entry.id, "local"))
        return {};
    if (isAutomatic(entry))
        return best(entry);
    const LocalProfile own = LocalProfile::from(kept(entry, "profile"));
    return entry.id == "ollama" ? own : own.elsewhere();
}

// From here on the user chooses, and "automatic" says so whatever they choose. It is
// there once there are settings of their own, also when Omargo chooses again.
// Starting afresh is also without what was found out
// about the settings that were there.
void Providers::Private::setOwn(const Entry &entry, const LocalProfile &profile, bool startAfresh, const Calibration &known) {
    const QString place = placeOf(entry), model = chosen(entry);
    if (!isKind(entry.id, "local") || model.isEmpty() || place.isEmpty())
        return;
    // What was compared before is about how it was. One that runs ends by itself then.
    if (const QString name = comparisonKey(entry.id, place, model); !comparisons.value(name).running)
        comparisons.remove(name);
    QJsonObject next{{"automatic", QJsonObject{{"on", false}}}, {"profile", (entry.id == "ollama" ? profile : profile.elsewhere()).kept()}};
    if (startAfresh)
        next["calibration"] = QJsonObject();
    else if (known.of > 0)
        next["calibration"] = known.kept();
    settings->setModelOptions(entry.id, place, model, next);
}

// Two servers on one PC share its graphics card, and would spoil what the other measures.
QString Providers::Private::elsewhere(const Entry &entry) const {
    const auto pcOf = [](const QUrl &address) { return JsonRequests::isThisPc(address) ? QStringLiteral("localhost") : address.host().toLower(); };
    const QString here = pcOf(serviceOf(entry));
    const auto among = [&](const auto &all) {
        for (auto one = all.cbegin(); one != all.cend(); ++one)
            if (one.key() != entry.id && isKind(one.key(), "local") && pcOf(one.value().second.address) == here)
                return one.key();
        return QString();
    };
    if (!benched.isEmpty())
        return tr("Omargo is comparing models on this PC now. Try this again when that is over.");
    for (const QString &other : {among(searches), among(trials), among(tests)})
        if (!other.isEmpty())
            return tr("Omargo is trying out a model of %1 now. Try this again when that is over.").arg(nameOf(other));
    return {};
}

LocalProfile Providers::Private::able(const Entry &entry, LocalProfile profile) const {
    const Ability can = abilities.value(version(entry));
    profile.direct = profile.direct && can.direct;
    if (can.most > 0)
        profile.context = qMin(profile.context, can.most);
    return profile;
}

Calibration Providers::Private::tried(const Entry &entry, const LocalProfile &profile) const {
    const QString version = this->version(entry);
    const FoundSettings found = this->found(entry);
    const Calibration own = Calibration::from(kept(entry, "calibration")), searched = found.isThere() ? found.pointing() : Calibration();
    // A search says it of the settings it came to, also when that were the standard ones
    // because the model did nothing right.
    const bool searchedNow = searched.isAbout(version, profile);
    if (isAutomatic(entry) || !own.isAbout(version, profile))
        return searchedNow ? searched : own;
    return own;
}

bool Providers::Private::mayPoint(const Entry &entry, const LocalProfile &profile) const {
    const Calibration known = tried(entry, profile);
    if (known.covers(version(entry), profile))
        return true;
    // It was shown to be bad at it, by a search or a comparison, so not even the standard
    // way is good enough. Who chooses for themselves may think otherwise.
    const bool showedNot = isAutomatic(entry) && known.isAbout(version(entry), profile);
    return !hasToShow(profile) && !showedNot;
}

QString Providers::Private::against(const Entry &entry) const {
    const LocalProfile now = inEffect(entry), best = able(entry, this->best(entry)), usual = able(entry, {});
    return best != now && best != usual ? "best" : usual != now ? "usual" : "";
}

ModelLoader *Providers::Private::loader(const Entry &entry) {
    const QString address = serviceOf(entry), model = chosen(entry), key = keys.value(entry.id);
    if (entry.id != "ollama")
        return new ModelLoader(address, key, model, ModelLoader::Other);
    return new ModelLoader(addressOf(entry), key, model, ModelLoader::Ollama, [this, guard = QPointer<Providers>(q), address = addressOf(entry), model](const auto &done) {
        if (guard)
            makeSure(address, model, done);
    });
}

QVariantMap Providers::Private::tuning(const Entry &entry) const {
    if (!isKind(entry.id, "local") || chosen(entry).isEmpty() || placeOf(entry).isEmpty())
        return {};
    const LocalProfile now = profile(entry), real = inEffect(entry);
    const FoundSettings found = this->found(entry);
    const QString version = this->version(entry);
    const bool automatic = isAutomatic(entry), shipped = entry.id == "ollama" && LocalProfile::shipped(chosen(entry));
    QVariantMap map{{"automatic", automatic}, {"from", !automatic ? "own" : found.isThere() ? "found" : shipped ? "shipped" : "standard"},
                    {"compact", now.compact}, {"normalized", now.normalized}, {"usual", now.isUsual()}, {"points", mayPoint(entry, real)}, {"against", against(entry)}};
    if (entry.id == "ollama") {
        const Ability can = abilities.value(version);
        QVariantList contexts;
        int context = LocalProfile::small; // Of those, the one that comes down to what it gets.
        for (const int size : LocalProfile::sizes())
            if (can.most <= 0 || size <= can.most || size == LocalProfile::small) {
                contexts << size;
                if (size <= real.context)
                    context = qMax(context, size);
            }
        map.insert({{"direct", now.direct}, {"canBeDirect", can.direct}, {"context", context}, {"contexts", contexts}, {"steady", now.steady}});
    }
    if (found.isThere())
        map["found"] = QVariantMap{{"on", found.on.toString(Qt::ISODate)}, {"right", found.right}, {"of", found.of}, {"late", found.late}, {"seconds", found.seconds},
                                   {"old", !version.isEmpty() && found.digest != version}};
    // Of another version, or asked in another way, it says nothing.
    if (const Calibration known = tried(entry, real); known.isAbout(version, real))
        map["tried"] = QVariantMap{{"hits", known.hits}, {"of", known.of}, {"ok", known.covers(version, real)}};
    return map;
}

QVariantMap Providers::Private::search(const Entry &entry) const {
    if (!isKind(entry.id, "local"))
        return {};
    BestSettings *going = searches.value(entry.id).first;
    QVariantMap map = going ? going->progress() : QVariantMap();
    map.insert({{"running", going != nullptr}, {"message", searchNotes.value(entry.id)}});
    return map;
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
    } else if (programOf(id)) {
        lookProgram(id, round, mayAskKeyring);
    } else if (id == "chatgpt") {
        if (!chatGpt->signedIn())
            later({"signin", chatGpt->note().isEmpty() ? tr("Sign in to use your ChatGPT plan.") : chatGpt->note(), {}, {}, {}, false});
        else if (mayAskKeyring || chatGpt->loaded())
            lookChatGpt(round);
        else
            later({"ready", tr("Using ChatGPT plan"), {}, {}, {}, false, "saved"});
    } else if (keySaved(id) && !keys.contains(id) && !mayAskKeyring) {
        later({"ready", tr("Your key is saved."), {}, {}, {}, false, "saved"});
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
    entry.proof = !found.proof.isEmpty() ? found.proof : found.state == "ready" && found.listed ? "found" : QString();
    if (!found.address.isEmpty())
        entry.address = found.address;
    const QString version = this->version(entry);
    // A server that is off keeps the models it had, so the choice still shows.
    if (found.listed) {
        entry.models = found.models;
        entry.leftOut = found.leftOut;
        entry.listed = true;
        // The first list may come after a conversation has begun.
        if (entry.automatic.isEmpty() && engine && made.provider == id)
            entry.automatic = made.model;
        bool there = false;
        for (const AiModel &model : found.models)
            there = there || model.id == entry.automatic;
        if (!there)
            entry.automatic = found.models.isEmpty() ? QString() : found.models.first().id;
        // The list of a plan stays in its maker's order, so the one to start with needn't be on top.
        if (!there && isKind(id, "subscription")) {
            QList<AiModel> sorted = found.models;
            ModelLists::sortByTaste(sorted, tasteOf(id));
            entry.automatic = sorted.isEmpty() ? QString() : sorted.first().id;
        }
    } else if (id == "custom" && found.state == "ready" && found.proof == "unsure") {
        // It had a list and no longer has one. The model may well be there still, so
        // its name stays, and from now on the user can write another one.
        entry.models.clear();
        entry.listed = false;
    }
    // Ollama's own look keeps track of that by itself.
    if (id != "ollama" && version != this->version(entry))
        comparisons.remove(comparisonKey(id, serviceOf(entry), chosen(entry)));
    // Why nothing could be compared was about that moment.
    comparisons.removeIf([&id](QHash<QString, Comparison>::iterator one) { return one.key().startsWith(id + '\n') && !one->running && one->scores.isEmpty(); });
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

// With the model the user picked, if they did.
bool Providers::Private::canBegin(const QString &id, const Found &found) const {
    const QString model = settings->providerOption(id, "model");
    return found.state == "ready"
        && (model.isEmpty() || std::any_of(found.models.cbegin(), found.models.cend(), [&](const AiModel &one) { return one.id == model; }));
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

    // The one that is in use comes before another that turns up.
    if (const QString last = entry(id)->address; bases.removeOne(last))
        bases.prepend(last);

    // All at the same time; the first in the list that is there wins, as soon
    // as those before it turn out not to be. One that is still loading its model
    // gives way to one that can begin, unless it is the one in use.
    auto answers = std::make_shared<QList<std::optional<Found>>>(bases.size());
    auto told = [this, id, round, answers, bases](int which, const Found &found) {
        (*answers)[which] = found;
        std::optional<Found> loading;
        QString proof;
        for (int i = 0; i < answers->size(); ++i) {
            const std::optional<Found> &answer = answers->at(i);
            if (!answer)
                return;
            if (proof.isEmpty())
                proof = answer->proof;
            if (answer->state.isEmpty() || (loading && !canBegin(id, *answer)))
                continue;
            const Entry &now = *entry(id);
            if (answer->state == "missing" && !(now.listed && now.address == bases[i])) {
                loading = answer;
                continue;
            }
            finish(id, round, *answer);
            return;
        }
        Found none = loading ? *loading : absent(id);
        // One the user set up can't be checked now. Any other just isn't there.
        const bool isTheirs = !settings->providerOption(id, "address").isEmpty() || !settings->providerOption(id, "model").isEmpty();
        none.proof = proof.isEmpty() && isTheirs ? "unsure" : proof;
        finish(id, round, none);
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
        return {"missing", tr("The server is still loading its model. Try again in a moment."), {}, {}, {}, false, "unsure"};
    if (isLimit(answer))
        return {{}, {}, {}, {}, {}, false, "limited"};
    return {};
}

// A server that is there, with the models it has that can do the work, and apart
// from those the ones that can't.
Found Providers::Private::local(const QString &id, const QString &base, QList<AiModel> models) const {
    const double memory = videoMemory();
    const auto rest = std::stable_partition(models.begin(), models.end(), [](const AiModel &model) { return model.lacks.isEmpty(); });
    const QList<AiModel> leftOut(rest, models.end());
    models.erase(rest, models.end());
    ModelLists::sortLocal(models, qint64(memory));
    Found found{"ready", tr("Ready."), {}, base, models, true, {}, leftOut};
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

// Somebody who brought a model and doesn't see it wants to know why.
QString Providers::Private::whyNot(const AiModel &model) {
    return model.lacks == "pictures" ? tr("it can't see pictures")
        : model.lacks == "tools" ? tr("it can't press buttons")
        : model.lacks == "both" ? tr("it can't see pictures or press buttons")
        : model.lacks == "cloud" ? tr("it runs in Ollama's cloud, so your screen would leave this PC")
                                 : tr("the server didn't say what it can do. Omargo asks again the next time it looks");
}

// The chosen one has its reason above already.
QStringList Providers::Private::aboutLeftOut(const Entry &entry) const {
    constexpr qsizetype most = 3;
    QList<AiModel> models = entry.leftOut;
    models.removeIf([model = chosen(entry)](const AiModel &one) { return one.id == model; });
    QStringList said;
    for (const AiModel &model : models.first(qMin(most, models.size())))
        said << tr("%1 isn't in the list: %2.").arg(model.name, whyNot(model));
    if (models.size() > most)
        said << tr("And %1 more.").arg(models.size() - most);
    return said;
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
        return {"missing", tr("%1 isn't running, or isn't on this PC yet.").arg(nameOf(id)), id == "ollama" ? howToGetOllama() : QString(), {}, {}, false};
    if (id == "llamacpp") {
        const double memory = videoMemory();
        const Suggestion good = suggestion(id, memory >= kLargeCard);
        const QString status = tr("%1 isn't running. This starts it with %2, which can see pictures and use tools. The first time "
                                  "that's a download of about %3 GB, for a graphics card with %4 GB or more.")
                                   .arg(nameOf(id), good.name, good.size, good.memory);
        return {"missing", memory > 0 ? status : status + ' ' + orLarger(id), good.command, {}, {}, false};
    }
    return {"missing", tr("%1 isn't running. Start it first.").arg(nameOf(id)),
            id == "ollama" ? "sudo systemctl enable --now ollama" : "lms server start", {}, {}, false};
}

// Arch has one for each make of graphics card. Without one of those there is no use in it, and
// elsewhere its own page knows best.
QString Providers::Private::howToGetOllama() const {
    if (QStandardPaths::findExecutable("pacman").isEmpty())
        return {};
    const QDir cards(places.graphicsCards);
    QString package;
    for (const QString &card : cards.entryList({"card*"}, QDir::Dirs)) {
        QFile file(cards.filePath(card + "/device/vendor"));
        if (card.contains('-') || !file.open(QIODevice::ReadOnly))
            continue;
        const QByteArray maker = file.readAll().trimmed();
        if (maker == "0x10de")
            package = "ollama-cuda"; // Next to the graphics of an AMD processor it is the card.
        else if (maker == "0x1002" && package.isEmpty() && videoMemory() >= 5e9)
            package = "ollama-rocm";
    }
    return package.isEmpty() ? QString() : "sudo pacman -S " + package + " && sudo systemctl enable --now ollama";
}

void Providers::Private::askOllama(const QString &base, const QString &key, const Told &told) {
    web->get(base + "/api/tags", JsonRequests::bearer(key), kLocalTimeout, [this, base, key, told](const JsonAnswer &answer) {
        if (!answer.ok() || !answer.body.contains("models")) {
            told(trouble(answer));
            return;
        }
        const QList<AiModel> all = ModelLists::ollama(answer.body);
        sinceVersions.start();
        if (all.isEmpty()) {
            told(local("ollama", base, {}));
            return;
        }
        // What each can do is another question, all asked at the same time, and
        // never again for the same version of a model.
        auto answers = std::make_shared<QList<Ability>>(all.size());
        auto left = std::make_shared<int>(all.size());
        auto one = [this, base, told, all, answers, left](qsizetype which, const Ability &can) {
            (*answers)[which] = can;
            if (--*left > 0)
                return;
            QList<AiModel> models;
            for (qsizetype i = 0; i < all.size(); ++i)
                if (AiModel model = all[i]; !answers->at(i).search) {
                    model.lacks = answers->at(i).lacks;
                    models << model;
                }
            told(local("ollama", base, models));
        };
        for (qsizetype i = 0; i < all.size(); ++i) {
            const AiModel &model = all[i];
            // One in Ollama's cloud has nothing to say that matters.
            if (!model.lacks.isEmpty()) {
                one(i, {model.lacks});
                continue;
            }
            saw(base, model.id, {true, false, true, model.digest});
            if (abilities.contains(model.digest)) {
                one(i, abilities.value(model.digest));
                continue;
            }
            web->postJson(base + "/api/show", {{"model", model.id}}, JsonRequests::bearer(key), kLocalTimeout,
                          [this, model, one, i](const JsonAnswer &answer) {
                if (!answer.ok())
                    return one(i, {"unsaid"});
                const Ability can{ModelLists::lacks(answer.body), ModelLists::isForSearch(answer.body), ModelLists::canAnswerDirectly(answer.body), ModelLists::mostContext(answer.body)};
                if (!model.digest.isEmpty() && can.lacks != "unsaid")
                    abilities.insert(model.digest, can);
                one(i, can);
            });
        }
    });
}

void Providers::Private::askVersion(const QString &address, const QString &model, const std::function<void(const Standing &)> &done) {
    QElapsedTimer waited;
    waited.start();
    web->get(address + "/api/tags", JsonRequests::bearer(keys.value("ollama")), places.patience, [this, model, done, waited](const JsonAnswer &answer) {
        Standing now;
        now.known = answer.ok() && answer.body.contains("models");
        // That is known at once, and a timer may be a little early.
        now.off = answer.status == 0 && waited.elapsed() < places.patience / 2;
        for (const AiModel &one : ModelLists::ollama(answer.body))
            if (now.known && one.id == model && one.lacks.isEmpty()) {
                now.here = true;
                now.version = one.digest;
            }
        done(now);
    });
}

// What a model showed it could do, that version of it did. The next one under the
// same name may not press at a place on its word, and neither may whichever it is
// while Ollama doesn't say. Without any of that it points as it always did.
void Providers::Private::saw(const QString &address, const QString &model, const Standing &now) {
    const QString name = versionKey(address, model);
    if (engine && made.provider == "ollama" && versionKey(made.address, made.model) == name && hasToShow(made.profile))
        engine->setPointing(made.points && now.here && now.version == made.version);
    // One that is gone for a moment may come back as it was.
    if (!now.here)
        return;
    if (const QString last = comparisonKey("ollama", address, model); versions.value(name) != now.version && !comparisons.value(last).running)
        comparisons.remove(last);
    versions.insert(name, now.version);
}

// Before anything goes to a model in Ollama. While Omargo runs, "ollama pull" can
// put another version under the same name and "ollama rm" can take it away, or the
// name can come to stand for a model in Ollama's cloud: that would send the screen
// there, which nobody agreed to.
void Providers::Private::makeSure(const QString &address, const QString &model, const std::function<void(const QString &)> &done) {
    sinceVersions.start();
    askVersion(address, model, [this, address, model, done](const Standing &now) {
        const QString name = versionKey(address, model);
        const bool isNews = !now.off && (!now.here || versions.value(name) != now.version);
        saw(address, model, now);
        if (isNews && name == versionKey(addressOf(*entry("ollama")), model))
            look("ollama", true);
        // Nothing gets to an Ollama that is off, and the request itself finds that out.
        done(now.here || now.off ? QString() : now.known ? notThere(model) : tr("Ollama doesn't say whether %1 is still there, so nothing was sent to it. Try again.").arg(model));
    });
}

// Known sooner than with the request, there is nothing to wait for by then.
void Providers::Private::checkVersion(const Entry &entry) {
    if (entry.id == "ollama" && !entry.busy && !(sinceVersions.isValid() && sinceVersions.elapsed() < places.stale))
        makeSure(addressOf(entry), chosen(entry), [](const QString &) {});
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
            // Whichever this is about, for setKey().
            if (!found.state.isEmpty())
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
            told({"ready", tr("This server doesn't say which models it has."), {}, base, {}, false, "unsure"});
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
                                                             : tr("%1 can't be reached right now.").arg(name), {}, {}, {}, false,
                                isLimit(answer) ? "limited" : "unsure"});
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
            finish("chatgpt", round, {in ? "ready" : "signin", error, {}, {}, {}, false, in ? "unsure" : ""});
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
                finish("chatgpt", round, {"ready", tr("%1 can't be reached right now.").arg("OpenAI"), {}, {}, {}, false, isLimit(answer) ? "limited" : "unsure"});
        });
    });
}

void Providers::Private::lookCodex(int round) {
    // Codex is a program of its own and can hang.
    QTimer::singleShot(kHostedTimeout, q, [this, round] {
        if (entry("codex")->round == round && entry("codex")->busy)
            finish("codex", round, {"missing", tr("Codex doesn't answer. Try again."), {}, {}, {}, false, "unsure"});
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

void Providers::Private::lookProgram(const QString &id, int round, bool chosen) {
    const QString name = nameOf(id);
    // A program of its own can hang.
    QTimer::singleShot(kHostedTimeout, q, [this, id, name, round] {
        if (entry(id)->round == round && entry(id)->busy)
            finish(id, round, {"missing", tr("%1 doesn't answer. Try again.").arg(name), {}, {}, {}, false, "unsure"});
    });
    const auto far = chosen ? ProgramEngine::Look::Account : ProgramEngine::Look::Here;
    places.programAccount(id, far, q, [this, id, name, round](const ProgramEngine::Account &account) {
        if (entry(id)->round != round)
            return;
        if (!account.installed)
            return finish(id, round, {"missing", tr("%1 isn't on this PC yet.").arg(name), {}, {}, {}, false});
        // Whether they are signed in shows with the first request then.
        if (account.trouble == ProgramEngine::Trouble::Silent)
            return finish(id, round, {"ready", tr("%1 doesn't get an answer right now. Is your internet on?").arg(name), {}, {}, {}, false, "unsure"});
        if (account.trouble == ProgramEngine::Trouble::Limit)
            return finish(id, round, {"ready", tr("Your plan's allowance for %1 is used up for now.").arg(name), {}, {}, {}, false, "limited"});
        if (account.trouble == ProgramEngine::Trouble::Unfit)
            return finish(id, round, {"missing", tr("This version of %1 doesn't work with Omargo. Update it first.").arg(name), {}, {}, {}, false});
        if (account.unasked)
            return finish(id, round, {"ready", tr("%1 is on this PC.").arg(name), {}, {}, {}, false, "saved"});
        if (!account.signedIn)
            return finish(id, round, {"signin", tr("%1 isn't signed in with a plan. Do that in a terminal first.").arg(name), programOf(id)->signIn, {}, {}, false});
        QList<AiModel> models;
        for (const ProgramEngine::Model &model : account.models)
            models << AiModel{model.id, model.name, model.note, 0, false, {}, {}, false, false};
        const QString status = account.plan.isEmpty() ? tr("Signed in through %1.").arg(name)
                                                      : tr("Signed in through %1, with your %2 plan.").arg(name, account.plan);
        // Without a list it is up to the program which one answers.
        finish(id, round, {"ready", status, {}, {}, models, !models.isEmpty()});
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
    entry.leftOut.clear();
    entry.listed = false;
    entry.automatic.clear();
    entry.address.clear();
    entry.proof.clear();
}

void Providers::Private::forgetKey(const QString &id) {
    ++keyChanges[id];
    savingKey.remove(id);
    keys.remove(id);
    settings->setProviderOption(id, "key", "");
    settings->dropModelOption(id, "tested");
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
    entry->proof.clear();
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
        // Another key can be another account, with other models.
        if (keys.value(id) != key)
            settings->dropModelOption(id, "tested");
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
    recipe.address = serviceOf(entry);
    if (isKind(entry.id, "local"))
        recipe.local = entry.id == "omarchy" || reachOf(recipe.address) != Reach::Internet;
    else if (entry.id == "chatgpt")
        recipe.session = chatGpt->session();
    recipe.fast = canBeFast(entry) && settings->providerOption(entry.id, "fast") == "yes";
    recipe.hears = hears(entry);
    recipe.profile = inEffect(entry);
    recipe.points = mayPoint(entry, recipe.profile);
    recipe.version = version(entry);
    recipe.automatic = isKind(entry.id, "local") && isAutomatic(entry);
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
    if (recipe.provider == "claudecode")
        return new ClaudeEngine({places.claudeCode, recipe.model}, q);
    if (recipe.provider == "antigravity")
        return new AntigravityEngine({places.antigravity, recipe.model}, q);
    if (recipe.provider == "grok")
        return new GrokEngine({places.grok, recipe.model}, q);
    ChatEngine::Options options{address, recipe.model, recipe.key, recipe.provider, recipe.local, recipe.profile, recipe.points};
    options.about = [this, guard = QPointer<Providers>(q), id = recipe.provider](const QString &model) {
        const Entry *entry = guard ? this->entry(id) : nullptr;
        if (entry)
            for (const AiModel &one : entry->models)
                if (one.id == model)
                    return one;
        return AiModel();
    };
    // Its own API is beside the one that recipe() has the address of.
    if (recipe.provider == "ollama") {
        options.larger = [this, guard = QPointer<Providers>(q)](const QString &model, int now) {
            const Entry *entry = guard ? this->entry("ollama") : nullptr;
            if (!entry || chosen(*entry) != model || isAutomatic(*entry))
                return 0;
            const int most = abilities.value(version(*entry)).most;
            for (const int size : LocalProfile::sizes())
                if (size > now && (most <= 0 || size <= most))
                    return size;
            return 0;
        };
        options.check = [this, guard = QPointer<Providers>(q), base = recipe.address.chopped(3)](const QString &model, const auto &done) {
            if (guard)
                makeSure(base, model, done);
        };
    }
    return new ChatEngine(options, q);
}

// Whether the engine there is can stay for what the user wants now. A turn that
// is running ends with the model it began with, asked to work as it was. After
// it, another model takes over the conversation.
bool Providers::Private::goesOn(const ProviderPlaces::Recipe &wanted, bool able) {
    if (made == wanted) {
        made.version = wanted.version;
        made.automatic = wanted.automatic;
        // The next request finds out again.
        if (!engine->busy())
            engine->setPointing(made.points);
        return true;
    }
    if (!made.isSameService(wanted))
        return false;
    if (engine->busy()) {
        // One that is stopped ends without a word, and who hears is another from then on.
        if (made.hears != wanted.hears && !ending->isActive())
            ending->start();
        return true;
    }
    // Nobody asked for what Omargo found out by itself, so that waits until the
    // conversation is over. It presses at a place only when it may both ways. Who turned
    // the switch off and changed nothing asked for nothing else either.
    const Entry &here = *entry(wanted.provider);
    if (made.automatic && (wanted.automatic || made.profile == wanted.profile || wanted.profile == this->able(here, best(here))) && made.isSameModel(wanted) && engine->idle() >= 0 && engine->idle() < places.conversation) {
        made.points = made.points && wanted.points;
        engine->setPointing(made.points);
        return true;
    }
    if (!able || made.isSameModel(wanted) || !engine->goOnWith({wanted.model, wanted.fast, wanted.hears, wanted.profile, wanted.points}))
        return false;
    made = wanted;
    announced = wanted;
    // What was still true of the model before isn't any more.
    emit q->changed();
    return true;
}

// Drops the engine when it isn't what the user wants anymore, and says when
// there is one to be had. A server that is off for a moment is neither: its
// engine keeps the conversation.
void Providers::Private::settle() {
    const Entry *now = entry(settings->provider());
    const ProviderPlaces::Recipe wanted = now ? recipe(*now) : ProviderPlaces::Recipe();
    const bool able = now && ready(*now, nullptr);
    dropTests();
    if (engine && !goesOn(wanted, able)) {
        Engine *old = std::exchange(engine, nullptr);
        announced = able ? std::optional(wanted) : std::nullopt;
        emit q->engineChanged();
        old->deleteLater();
    } else if (!engine && able && announced != wanted) {
        announced = wanted;
        emit q->engineChanged();
    }
}

// What comes of its requests, as far as that says how the provider is.
void Providers::Private::listen(Engine *engine, const QString &id, Qt::ConnectionType when) {
    QObject::connect(engine, &Engine::failed, q, [this, id](Engine::Problem problem) {
        if (problem == Engine::Problem::Limit || problem == Engine::Problem::Unreachable)
            learn(id, problem == Engine::Problem::Limit ? "limited" : "unsure");
    }, when);
    // The one in use may have gone on with another model.
    QObject::connect(engine, &Engine::turnFinished, q, [this, id, engine, model = chosen(*entry(id))] {
        if (chosen(*entry(id)) == (engine == this->engine ? made.model : model))
            learn(id, "found");
    }, when);
}

// As the user knows it, also when it is up to the program which one that is.
QString Providers::Private::modelName(const Entry &entry) const {
    const QString model = chosen(entry);
    for (const AiModel &one : entry.models)
        if (one.id == model && !one.name.isEmpty())
            return one.name;
    return !model.isEmpty() ? model : programOf(entry.id) ? tr("The model that %1 picks itself").arg(nameOf(entry.id)) : nameOf(entry.id);
}

void Providers::Private::runTest(const QString &id) {
    QString why;
    const Entry &entry = *this->entry(id);
    if (!ready(entry, &why)) {
        emit q->tested(id, false, why);
        return;
    }
    const ProviderPlaces::Recipe now = recipe(entry);
    Engine *engine = q->engineApart(id);
    listen(engine, id, Qt::DirectConnection); // So it is known by the time the test says so.
    auto *test = new PressTest(engine, q);
    tests.insert(id, {test, now});
    QObject::connect(test, &PressTest::finished, q, [this, id, test, now](bool ok, const QString &message) {
        tests.remove(id);
        test->deleteLater();
        // No answer in time, or no way to the model, says nothing about it.
        const PressTest::Outcome outcome = test->outcome();
        if (outcome != PressTest::TimedOut && outcome != PressTest::Trouble)
            keepTest(now, ok);
        if (ok)
            learn(id, "found");
        emit q->changed(); // What is known of it is in the list as well.
        emit q->tested(id, ok, message);
    });
    // How a small model on a PC is asked to work depends on the shortest question, and its
    // seconds are measured another way: see ModelTrial.
    isKind(id, "local") ? test->start() : test->ask(modelName(entry));
}

// What a test finds is about the model and the settings it began with. Once
// those are others it says nothing.
void Providers::Private::dropTests() {
    const QString why = tr("Something was changed in the meantime, so this stopped. Try it again.");
    for (const QString &id : tests.keys()) {
        const ProviderPlaces::Recipe now = recipe(*entry(id)), then = tests.value(id).second;
        if (then == now && then.version == now.version)
            continue;
        PressTest *test = tests.take(id).first;
        test->disconnect(q);
        delete test;
        emit q->tested(id, false, why);
    }
    for (const QString &id : trials.keys()) {
        const ProviderPlaces::Recipe now = recipe(*entry(id));
        if (trials.value(id).second.isSameModel(now) && trials.value(id).second.profile == now.profile && trials.value(id).second.version == now.version)
            continue;
        const auto [trial, then] = trials.take(id);
        trial->cancel();
        trial->deleteLater();
        tellComparison(then, {}, true, why);
    }
    // Which settings are in use has nothing to do with which are best.
    for (const QString &id : searches.keys()) {
        const ProviderPlaces::Recipe now = recipe(*entry(id)), then = searches.value(id).second;
        if (now.address != then.address || now.key != then.key)
            endSearch(id, why);
        else if (now.model != then.model)
            endSearch(id, tr("Omargo stopped looking for the best settings for %1, because you chose another model. Nothing was changed.").arg(then.model));
        else if (now.version != then.version)
            endSearch(id, tr("This stopped, because %1 was updated in the meantime. Nothing was changed.").arg(then.model));
    }
}

void Providers::Private::endSearch(const QString &id, const QString &why) {
    const auto [search, of] = searches.take(id);
    if (!search)
        return;
    search->cancel();
    search->deleteLater();
    searchNotes[id] = why;
    leaveModel(id, of);
    emit q->changed();
}

// The way the next request wants it, or out of the way when that is another AI's.
void Providers::Private::leaveModel(const QString &id, const ProviderPlaces::Recipe &of) {
    if (id != "ollama")
        return;
    stopLeaving();
    askVersion(of.address.chopped(3), of.model, [this, id, of, mine = leaves](const Standing &now) {
        // One that is in Ollama's cloud by now, or gone, is asked nothing at all.
        if (mine != leaves || !now.here)
            return;
        const Entry &entry = *this->entry(id);
        const bool used = engine && made.provider == id && made.model == of.model && made.address == of.address;
        if (used && engine->busy())
            return;
        const bool stays = settings->provider() == id && chosen(entry) == of.model && serviceOf(entry) == of.address;
        if (!stays)
            return ModelLoader::leave(web, of.address.chopped(3), of.key, of.model, 0);
        // A conversation that goes on has the room that it began with.
        leaving = new JsonRequests(q);
        ModelLoader::leave(leaving, of.address.chopped(3), of.key, of.model, used ? made.profile.context : inEffect(entry).context);
    });
}

void Providers::Private::stopLeaving() {
    ++leaves;
    if (leaving)
        std::exchange(leaving, nullptr)->deleteLater();
}

// The search is out of the way by now, so what is kept here can't stop it.
void Providers::Private::keepFound(const QString &id, const ProviderPlaces::Recipe &of, const BestSettings::Result &result) {
    const bool nothing = result.score.right() == 0;
    FoundSettings found;
    found.digest = of.version;
    // Then it goes as it would without a search, which at least isn't slower.
    found.profile = !nothing ? result.profile : id == "ollama" ? LocalProfile::shipped(of.model).value_or(LocalProfile()) : LocalProfile();
    found.on = QDate::currentDate();
    found.right = result.score.right();
    found.of = ModelTrial::each;
    found.late = result.score.timedOut;
    found.seconds = result.score.seconds();
    found.hits = result.hits;
    found.pictures = result.pictures;
    found.onCard = result.score.onCard;
    QJsonObject next{{"found", found.kept()}};
    const Entry &entry = *this->entry(id);
    const Calibration pointing = found.pointing();
    const bool good = pointing.covers(of.version, found.profile);
    // The newest that is known of these settings, also for who chooses them.
    if (Calibration::from(kept(entry, "calibration")).isAbout(of.version, found.profile))
        next["calibration"] = pointing.kept();
    // It is the same task as the test has. No answer in time says nothing there either.
    if (isAutomatic(entry) && (good || !result.slow)) {
        ProviderPlaces::Recipe now = of;
        now.profile = found.profile;
        next["tested"] = testRecord(now, good);
    }
    comparisons.remove(comparisonKey(id, of.address, of.model));
    // Omargo found it out, also when the user turned the switch off since: see goesOn().
    if (engine && made.provider == id && made.model == of.model)
        made.automatic = true;
    settings->setModelOptions(id, LocalProfile::endpoint(of.address), of.model, next);
}

// The user goes first. Both would have the model loaded in turns, and what the
// search measures wouldn't be true.
void Providers::Private::mind() {
    if (searches.isEmpty())
        return minding->stop();
    // Something short may have come and gone since the last time.
    const bool asked = isLocalBusy() || (engine && isKind(made.provider, "local") && engine->idle() >= 0 && engine->idle() <= minding->interval());
    if (asked)
        sinceBusy.start();
    const bool quiet = !asked && (!sinceBusy.isValid() || sinceBusy.elapsed() >= places.quiet);
    for (const auto &[search, of] : std::as_const(searches)) {
        if (asked)
            search->hold();
        else if (quiet)
            search->goOn();
    }
}

QVariantMap Providers::Private::comparison(const Entry &entry) const {
    if (!isKind(entry.id, "local"))
        return {};
    const Comparison last = comparisons.value(comparisonKey(entry.id, serviceOf(entry), chosen(entry)));
    return {{"running", last.running}, {"scores", last.scores}, {"message", last.message}};
}

void Providers::Private::tellComparison(const ProviderPlaces::Recipe &of, const QVariantList &scores, bool over, const QString &message) {
    comparisons[comparisonKey(of.provider, of.address, of.model)] = {!over, scores, message};
    emit q->changed();
    emit q->compared(of.provider, scores, over, message);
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
    if (!d->places.programAccount)
        d->places.programAccount = [places](const QString &id, ProgramEngine::Look far, QObject *context, const ProgramEngine::Told &told) {
            if (id == "claudecode")
                ClaudeEngine::look(places.claudeCode, context, told);
            else if (id == "antigravity")
                AntigravityEngine::look(places.antigravity, far, context, told);
            else
                GrokEngine::look(places.grok, far, context, told);
        };
    d->web = new JsonRequests(this);
    d->ending = new QTimer(this);
    d->ending->setSingleShot(true);
    d->ending->setInterval(250);
    connect(d->ending, &QTimer::timeout, this, [this] {
        if (d->engine && d->engine->busy())
            d->ending->start();
        else
            emit changed();
    });
    d->minding = new QTimer(this);
    d->minding->setInterval(qMin(250, d->places.quiet));
    connect(d->minding, &QTimer::timeout, this, [this] { d->mind(); });
    d->chatGpt = new ChatGptLogin(settings, secrets, places.chatGpt, this);
    d->openRouter = new OpenRouterLogin(places.openRouterLogin, this);
    d->inUse = settings->provider();
    for (const Kind &kind : kKinds) {
        Entry entry;
        entry.id = kind.id;
        d->entries << entry;
    }

    connect(settings, &Settings::changed, this, [this, hearing = settings->hearing()]() mutable {
        // Where the sound goes is part of what is said of Codex.
        if (std::exchange(hearing, d->settings->hearing()) != d->settings->hearing())
            emit changed();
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
            // It may be somebody else's account.
            d->settings->dropModelOption("chatgpt", "tested");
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
    for (const auto &[test, recipe] : std::as_const(d->tests))
        delete test;
    for (const auto &[trial, recipe] : std::as_const(d->trials))
        delete trial;
    for (const auto &[search, recipe] : std::as_const(d->searches))
        delete search;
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

Providers::Here Providers::here() const {
    Here here;
    here.videoMemory = d->videoMemory() / 1e9;
    const Entry *ollama = d->entry("ollama");
    const QString theirs = ollama ? d->addressOf(*ollama) : QString();
    here.ollama = ollama && reachOf(theirs) == Reach::ThisPc ? theirs : d->places.ollama;
    const QString id = m_settings->provider();
    const Entry *entry = d->entry(id);
    const Kind *kind = entry ? kindOf(id) : nullptr;
    if (!kind || qstrcmp(kind->kind, "local") != 0 || (id != "omarchy" && reachOf(d->addressOf(*entry)) != Reach::ThisPc))
        return here;
    here.model = d->chosen(*entry);
    here.server = d->serviceOf(*entry);
    // Ollama can be given as another server too, and is the same one then.
    const QUrl server(here.server), same(here.ollama);
    here.isInOllama = id == "ollama" || (server.port(80) == same.port(80) && reachOf(here.server) == Reach::ThisPc);
    here.context = id == "ollama" ? d->inEffect(*entry).context : 0;
    return here;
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
    const Entry *entry = d->entry(id);
    if (!entry)
        return;
    // Why a search stopped was about the one before.
    if (!d->searches.contains(id) && d->chosen(*entry) != model)
        d->searchNotes.remove(id);
    m_settings->setProviderOption(id, "model", model);
    emit changed();
}

void Providers::setFast(const QString &id, bool fast) {
    if (!d->entry(id))
        return;
    m_settings->setProviderOption(id, "fast", fast ? "yes" : "");
    emit changed();
}

void Providers::tune(const QString &id, const QString &option, const QVariant &value) {
    const Entry *entry = d->entry(id);
    if (!entry)
        return;
    LocalProfile profile = d->profile(*entry);
    if (option == "direct")
        profile.direct = value.toBool();
    else if (option == "context")
        profile.context = LocalProfile::size(value.toInt());
    else if (option == "compact")
        profile.compact = value.toBool();
    else if (option == "normalized")
        profile.normalized = value.toBool();
    else if (option == "steady")
        profile.steady = value.toBool();
    d->setOwn(*entry, profile);
    emit changed();
}

void Providers::setAutomatic(const QString &id, bool on) {
    const Entry *entry = d->entry(id);
    if (!entry || !isKind(id, "local") || d->chosen(*entry).isEmpty() || d->placeOf(*entry).isEmpty() || on == d->isAutomatic(*entry))
        return;
    // Without settings of their own yet, the user begins with those that are in use, and
    // with what is known about those.
    if (!on && d->kept(*entry, "automatic").isEmpty()) {
        // All at once, or the engine goes by a half of it.
        d->setOwn(*entry, d->profile(*entry), false, d->tried(*entry, d->inEffect(*entry)));
    } else {
        // It would go on out of sight, and stand in the way of a search.
        cancelComparing(id);
        d->comparisons.remove(d->comparisonKey(id, d->serviceOf(*entry), d->chosen(*entry)));
        m_settings->setModelOption(id, d->placeOf(*entry), d->chosen(*entry), "automatic", {{"on", on}});
    }
    emit changed();
}

void Providers::resetTuning(const QString &id) {
    const Entry *entry = d->entry(id);
    if (!entry)
        return;
    d->setOwn(*entry, {}, true);
    emit changed();
}

void Providers::findBest(const QString &id) {
    const Entry *entry = d->entry(id);
    if (!entry || !isKind(id, "local") || d->searches.contains(id) || d->trials.contains(id) || d->tests.contains(id))
        return;
    QString why = d->elsewhere(*d->entry(id));
    if (!why.isEmpty() || !d->ready(*entry, &why)) {
        d->searchNotes[id] = why;
        emit changed();
        return;
    }
    d->stopLeaving();
    const ProviderPlaces::Recipe of = d->recipe(*entry);
    const Private::Ability can = d->abilities.value(of.version);
    const bool ollama = id == "ollama";
    const auto make = [this, of](const LocalProfile &profile, bool points) {
        ProviderPlaces::Recipe recipe = of;
        recipe.profile = profile;
        recipe.points = points;
        return d->build(recipe);
    };
    auto *search = new BestSettings({ollama, can.direct, can.most}, make, d->loader(*entry), this);
    // What comes of it is for this very search, as long as nobody ended it.
    const auto ended = [this, id, search] { return d->searches.value(id).first != search; };
    connect(search, &BestSettings::progressed, this, &Providers::changed);
    connect(search, &BestSettings::stopped, this, [this, id, ended](const QString &message) {
        if (!ended())
            d->endSearch(id, tr("This stopped halfway, and nothing was changed.") + ' ' + message);
    });
    connect(search, &BestSettings::cannotLoad, this, [this, id, ended, of](const QString &problem) {
        if (!ended())
            d->endSearch(id, tr("%1 couldn't load %2, so nothing was changed. Close what uses a lot of memory, and try again.").arg(d->nameOf(id), of.model)
                             + (problem.isEmpty() ? QString() : ' ' + tr("It said: %1").arg(problem.simplified().left(200))));
    });
    connect(search, &BestSettings::found, this, [this, id, ended, of, search, ollama](const BestSettings::Result &result) {
        const auto keep = [this, id, of, search, result] {
            // It is over first, so that what it changes can't stop it.
            d->searches.remove(id);
            search->deleteLater();
            d->keepFound(id, of, result);
            d->leaveModel(id, of);
            emit changed();
        };
        if (ended())
            return;
        // No other server has more to say about it than its last list did.
        if (!ollama)
            return keep();
        d->askVersion(of.address.chopped(3), of.model, [this, id, ended, of, keep](const Private::Standing &now) {
            if (ended())
                return;
            if (now.version == of.version)
                return keep();
            d->endSearch(id, now.here ? tr("This stopped, because %1 was updated in the meantime. Nothing was changed.").arg(of.model)
                                      : tr("This stopped halfway, and nothing was changed.") + ' ' + d->notThere(of.model));
            d->look(id, true);
        });
    });
    d->searches.insert(id, {search, of});
    d->searchNotes.remove(id);
    d->minding->start();
    search->start(d->places.limit);
    // The user may be busy with it already.
    d->mind();
}

void Providers::stopFinding(const QString &id) { d->endSearch(id, tr("You stopped this. Nothing was changed.")); }

bool Providers::isTryingOut() const { return isKind(m_settings->provider(), "local") && !(d->searches.isEmpty() && d->trials.isEmpty() && d->benched.isEmpty()); }

void Providers::bench(const QString &id, const QString &model, const std::function<void(const Bench &)> &then) {
    Entry *entry = d->entry(id);
    if (!entry)
        return;
    const auto go = [this, id, model, then] {
        Entry one = *d->entry(id);
        one.instead = model;
        const bool local = isKind(id, "local");
        Bench bench;
        bench.why = !local ? QString() : d->tests.contains(id) || d->searches.contains(id) || d->trials.contains(id)
                ? tr("This model is busy with made-up tasks already. Try again when that is over.")
                : d->isLocalBusy() ? tr("Omargo is working with a model on this PC now. Try this again when that is over.") : d->elsewhere(one);
        if (!bench.why.isEmpty() || !d->ready(one, &bench.why))
            return then(bench);
        const ProviderPlaces::Recipe recipe = d->recipe(one);
        bench.fast = recipe.fast;
        bench.name = recipe.fast ? tr("%1, fast").arg(d->modelName(one)) : d->modelName(one);
        bench.setup.make = [this, recipe] { return d->build(recipe); };
        bench.setup.local = local;
        if (local) {
            d->stopLeaving();
            d->benched = id;
            bench.hold = std::shared_ptr<void>(nullptr, [this, id, recipe, guard = QPointer<Providers>(this)](void *) {
                if (!guard)
                    return;
                d->benched.clear();
                d->leaveModel(id, recipe);
            });
            // One for each, as compare() has it: it goes with who asked.
            bench.setup.load = [loader = std::shared_ptr<ModelLoader>(d->loader(one)), context = recipe.profile.context](const auto &done) {
                loader->load(context, [done](const ModelLoader::Loaded &loaded) {
                    const QString said = loaded.problem.isEmpty() ? tr("The model couldn't be loaded.") : loaded.problem.simplified().left(200);
                    done(loaded.onCard, loaded.how == ModelLoader::Loaded::Yes ? QString() : said);
                });
            };
        }
        then(bench);
    };
    if (d->ready(*entry, nullptr) && !entry->busy)
        return go();
    entry->waiting << go;
    // A look that left the key in the keyring isn't enough for this.
    if (!entry->busy || (d->keySaved(id) && !d->keys.contains(id)))
        d->look(id, true);
}

void Providers::compare(const QString &id) {
    const Entry *entry = d->entry(id);
    if (!entry || !isKind(id, "local") || d->trials.contains(id) || d->searches.contains(id))
        return;
    QString why = d->elsewhere(*d->entry(id));
    const ProviderPlaces::Recipe now = d->recipe(*entry);
    if (!why.isEmpty() || !d->ready(*entry, &why)) {
        d->tellComparison(now, {}, true, why);
        return;
    }
    const QString against = d->against(*entry);
    if (against.isEmpty())
        return;
    d->stopLeaving();
    const bool ollama = id == "ollama";
    const QString digest = now.version, endpoint = d->placeOf(*entry);
    ProviderPlaces::Recipe other = now;
    other.profile = d->able(*entry, against == "best" ? d->best(*entry) : LocalProfile());
    other.points = d->mayPoint(*entry, other.profile);
    // Neither side may have it easier with a picture that the model read before.
    ModelLoader *loader = d->loader(*entry);
    const auto afresh = [loader](int context) {
        return [loader, context](const auto &done) {
            loader->load(context, [done](const ModelLoader::Loaded &loaded) {
                const QString said = loaded.problem.isEmpty() ? tr("The model couldn't be loaded.") : loaded.problem.simplified().left(200);
                done(loaded.onCard, loaded.how == ModelLoader::Loaded::Yes ? QString() : said);
            });
        };
    };
    auto *trial = new ModelTrial({{"now", [this, now](const auto &) { return d->build(now); }, afresh(now.profile.context)},
                                  {against, [this, other](const auto &) { return d->build(other); }, afresh(other.profile.context)}}, this);
    loader->setParent(trial);
    d->trials.insert(id, {trial, now});
    const auto tell = [this, trial, now](bool over, const QString &message) {
        QVariantList scores;
        for (const ModelTrial::Score &score : trial->scores())
            scores << score.map();
        d->tellComparison(now, scores, over, message);
    };
    connect(trial, &ModelTrial::progress, this, [tell] { tell(false, {}); });
    connect(trial, &ModelTrial::through, this, [this, id, trial, digest, endpoint, now, ollama](int setup) {
        // It may have become another version under the same name.
        if (setup != 0 || digest.isEmpty())
            return;
        const ModelTrial::Score &score = trial->scores()[0];
        const Calibration found{digest, now.profile, score.pointed, score.points};
        const Entry &entry = *d->entry(id);
        if (d->chosen(entry) != now.model || d->placeOf(entry) != endpoint)
            return;
        const auto keep = [this, id, endpoint, model = now.model, found] {
            QJsonObject next{{"calibration", found.kept()}};
            // The newest that is known of these settings, also for when Omargo chooses them.
            FoundSettings searched = d->found(*d->entry(id));
            if (searched.isThere() && searched.pointing().isAbout(found.digest, found.profile)) {
                searched.hits = found.hits;
                searched.pictures = found.of;
                next["found"] = searched.kept();
            }
            m_settings->setModelOptions(id, endpoint, model, next);
            emit changed();
        };
        // No other server has more to say about it than its last list did.
        if (!ollama)
            return keep();
        d->askVersion(d->addressOf(entry), now.model, [this, keep, found](const Private::Standing &standing) {
            if (standing.version != found.digest) {
                d->look("ollama", true);
                return;
            }
            keep();
        });
    });
    connect(trial, &ModelTrial::finished, this, [this, id, trial, tell](const QString &message) {
        d->trials.remove(id);
        tell(true, message);
        trial->deleteLater();
    });
    d->comparisons[d->comparisonKey(id, now.address, now.model)] = {true, {}, {}};
    emit changed();
    trial->start(d->places.limit);
}

void Providers::cancelComparing(const QString &id) {
    const auto [trial, recipe] = d->trials.take(id);
    if (!trial)
        return;
    trial->cancel();
    QVariantList scores;
    for (const ModelTrial::Score &score : trial->scores())
        scores << score.map();
    trial->deleteLater();
    d->tellComparison(recipe, scores, true, {});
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
        emit signInFinished(id, false, programOf(id) ? tr("Run “%1” in a terminal to sign in.").arg(programOf(id)->signIn)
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
    if (d->searches.contains(id) || d->trials.contains(id)) {
        emit tested(id, false, tr("This model is busy with made-up tasks already. Try again when that is over."));
        return;
    }
    if (const QString why = isKind(id, "local") ? d->elsewhere(*d->entry(id)) : QString(); !why.isEmpty()) {
        emit tested(id, false, why);
        return;
    }
    // Which models there are may be about to come in, and with that which one this is about.
    if (d->ready(*entry, nullptr) && !entry->busy) {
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

bool Providers::isLooking() const {
    const Entry *entry = d->entry(m_settings->provider());
    return entry && entry->busy && (entry->state == "checking" || (d->keySaved(entry->id) && !d->keys.contains(entry->id)));
}

void Providers::whenKnown(const std::function<void()> &then) {
    if (isLooking())
        d->entry(m_settings->provider())->waiting << then;
    else
        then();
}

Engine *Providers::engineApart(const QString &id, QString *why) {
    const Entry *entry = d->entry(id);
    return entry && d->ready(*entry, why) ? d->build(d->recipe(*entry)) : nullptr;
}

bool Providers::hears() const {
    const QVariantMap now = current();
    if (d->engine && d->engine->busy() && d->made.provider == now.value("id") && d->made.model != now.value("model"))
        return d->made.hears;
    return now.value("hears").toBool();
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
    d->checkVersion(*entry);
    const ProviderPlaces::Recipe wanted = d->recipe(*entry);
    if (d->engine && !d->goesOn(wanted, true))
        std::exchange(d->engine, nullptr)->deleteLater();
    if (!d->engine) {
        d->made = wanted;
        d->announced = wanted;
        d->engine = d->build(wanted);
        d->listen(d->engine, wanted.provider, Qt::QueuedConnection);
        // What was changed during a task, after it.
        connect(d->engine, &Engine::turnFinished, this, [this] { d->settle(); }, Qt::QueuedConnection);
        connect(d->engine, &Engine::failed, this, [this] { d->settle(); }, Qt::QueuedConnection);
    }
    return d->engine;
}
