#pragma once

#include <QCoreApplication>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

// One model a provider offers.
struct AiModel {
    QString id;
    QString name;
    QString note;
    qint64 size = 0; // In bytes on this PC, when known.
    bool loaded = false; // In memory already, so it answers at once.
    QString digest; // Ollama's own name for exactly this version of it.
    QString address; // Of its own server, when every model has one.
    bool fast = false; // Can answer in OpenAI's fast mode.
    bool hears = false; // Takes sound, by the way Omargo reaches it.
    // Why it can't do Omargo's work, when that is worth a word: "pictures", "tools",
    // "both", "cloud" (it runs somewhere else), or "unsaid". Empty for one that can.
    QString lacks = {};
    bool thinks = false; // And can be asked to do less of it.
};

// The lists each service gives, down to the models that can do Omargo's work:
// see pictures and call tools. Where a service doesn't say, its models stay.
class ModelLists {
    Q_DECLARE_TR_FUNCTIONS(ModelLists)

public:
    // Everything in Ollama. What lacks nothing here runs on this PC, but what each
    // can do takes a second question: lacks() reads the answer, as in AiModel.
    static QList<AiModel> ollama(const QJsonObject &tags);
    static QString lacks(const QJsonObject &ollamaShow);
    // It only turns text into numbers, so nobody expects to talk to it.
    static bool isForSearch(const QJsonObject &ollamaShow);
    // It thinks before it answers, and can be asked not to.
    static bool canAnswerDirectly(const QJsonObject &ollamaShow);
    // How many tokens it takes at the most, or 0 when that isn't said.
    static int mostContext(const QJsonObject &ollamaShow);

    // These two also have what can't do the work, with what it lacks.
    static QList<AiModel> lmStudio(const QJsonObject &answer);
    static QList<AiModel> lmStudioOlder(const QJsonObject &answer);
    // With /props beside it, which says what the one loaded model can do.
    static QList<AiModel> llamaCpp(const QJsonObject &models, const QJsonObject &props);
    static QList<AiModel> openAiCompatible(const QJsonObject &answer);
    static QList<AiModel> chatGpt(const QJsonObject &answer);
    static QList<AiModel> openAi(const QJsonObject &answer);
    static QList<AiModel> anthropic(const QJsonObject &answer);
    static QList<AiModel> gemini(const QJsonObject &answer);
    static QList<AiModel> mistral(const QJsonObject &answer);
    static QList<AiModel> openRouter(const QJsonObject &answer);

    // Loaded first, then the largest that fits in the video memory, then the rest
    // from small to large. With no video memory known, small to large.
    static void sortLocal(QList<AiModel> &models, qint64 videoMemory);
    // Models matching the first of these patterns come first, the newest version
    // of each in front. The rest keep the order the service gave them.
    static void sortByTaste(QList<AiModel> &models, const QStringList &taste);
};
