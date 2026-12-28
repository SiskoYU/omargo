#pragma once

#include <QList>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <functional>

#include "chatgptlogin.h"
#include "codexengine.h"
#include "openrouterlogin.h"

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
    QString codex = "codex";
    std::function<void(QObject *context, std::function<void(bool installed, bool signedIn, const QString &plan)> done)>
        codexAccount;
    std::function<void(QObject *context, std::function<void(const QList<CodexEngine::Model> &models)> done)> codexModels;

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

        bool operator==(const Recipe &other) const {
            return provider == other.provider && address == other.address && model == other.model && key == other.key
                && local == other.local && session == other.session && fast == other.fast;
        }
        bool operator!=(const Recipe &other) const { return !(*this == other); }
    };
    // Makes the engine, when it isn't the real one that is wanted.
    std::function<Engine *(const Recipe &recipe)> engine;
};
