#pragma once

#include <QList>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <functional>

#include "chatgptlogin.h"
#include "codexengine.h"
#include "localprofile.h"
#include "openrouterlogin.h"
#include "programengine.h"

// Where Providers finds everything outside Omargo. A test puts its own servers
// and programs here, so it never reaches a real one.
struct ProviderPlaces {
    // The usual address of each server on this PC. llama.cpp moved to a new port,
    // and older ones are still on the one before.
    QString ollama = "http://localhost:11434";
    QStringList llamaCpp{"http://127.0.0.1:9931", "http://127.0.0.1:8080"};
    QString lmStudio = "http://localhost:1234";

    // Where Omarchy writes which models it runs, and the key its servers want.
    // Empty means the user's own.
    QString omarchyState;
    QString omarchyKey;
    // Where the kernel says how much memory each graphics card has, if it does.
    QString graphicsCards = "/sys/class/drm";

    QString openAi = "https://api.openai.com/v1";
    QString anthropic = "https://api.anthropic.com";
    QString gemini = "https://generativelanguage.googleapis.com/v1beta/openai";
    QString mistral = "https://api.mistral.ai/v1";
    QString openRouter = "https://openrouter.ai/api/v1";

    ChatGptLogin::Places chatGpt;
    OpenRouterLogin::Places openRouterLogin;
    QString codex = "codex", claudeCode = "claude", antigravity = "agy", grok = "grok";
    // How old may be what Omargo knows about the versions in Ollama when it gets
    // ready for a request, in milliseconds. Right before the request it asks anyway.
    int stale = 60000;
    // How long it waits for Ollama to say that a model is still there, also in milliseconds.
    int patience = 15000;
    // How long a made-up task of a comparison or a search may take, how long nothing
    // may be asked of Omargo before a search goes on, and how long after its last
    // answer a conversation keeps the settings it began with.
    int limit = 60000, quiet = 10000, conversation = 5 * 60 * 1000;
    std::function<void(QObject *context, std::function<void(bool installed, bool signedIn, const QString &plan)> done)>
        codexAccount;
    std::function<void(QObject *context, std::function<void(const QList<CodexEngine::Model> &models)> done)> codexModels;
    // The same for the other programs, by the id of the provider.
    std::function<void(const QString &id, ProgramEngine::Look far, QObject *context, ProgramEngine::Told told)> programAccount;

    // What an engine is made from.
    struct Recipe {
        QString provider;
        QString address;
        QString model;
        QString key;
        bool local = false; // On this PC or the user's own network.
        int session = 0; // Which sign-in it belongs to.
        bool fast = false; // In OpenAI's fast mode.
        // The model takes sound. That follows from the model, and a list that
        // couldn't be read for once is no reason for another engine.
        bool hears = false;
        // How a model on a local server is asked to work, as far as it can, and
        // whether it may press at a place in the picture then.
        LocalProfile profile;
        bool points = true;
        // Which version of the model there was by then. That isn't something the
        // user wants: another one is no reason for another engine.
        QString version = {};
        // The settings are Omargo's own choice. What the user chooses counts at once.
        bool automatic = false;

        bool operator==(const Recipe &other) const { return isSameModel(other) && profile == other.profile && points == other.points; }
        bool operator!=(const Recipe &other) const { return !(*this == other); }
        // All that differs is how it is asked to work.
        bool isSameModel(const Recipe &other) const { return isSameService(other) && model == other.model && fast == other.fast; }
        // That, or which of its models answers and how fast.
        bool isSameService(const Recipe &other) const {
            return provider == other.provider && address == other.address && key == other.key && local == other.local
                && session == other.session;
        }
    };
    // Makes the engine, when it isn't the real one that is wanted.
    std::function<Engine *(const Recipe &recipe)> engine;
};
