#pragma once

#include "httpengine.h"
#include "localprofile.h"
#include "modellists.h"

// The Chat Completions API, which nearly every local server and many hosted
// ones speak: llama.cpp, LM Studio, OpenRouter, Mistral, Gemini. Ollama speaks
// it too, but only its own API takes a context size, and the 4k tokens it has
// without one on most PCs fill up within a few steps.
class ChatEngine : public HttpEngine {
    Q_OBJECT

public:
    struct Options {
        QUrl address; // http://localhost:11434/v1
        QString model;
        QString key;
        QString provider; // As in Providers: ollama, llamacpp, lmstudio, openrouter, mistral, gemini, custom.
        bool local = false;
        // For a server of the user's own: how the model is asked to work, and whether
        // it may press at a place in the picture then. All but the short list and the
        // units of a place is for Ollama alone, and asking for a direct answer for a
        // model that says it can do without its thoughts.
        LocalProfile profile = {};
        bool points = true;
        // Asked before every request whether that may go to this model, and answered
        // with why not, or nothing.
        std::function<void(const QString &model, std::function<void(const QString &problem)> done)> check = {};
        // The next larger context that the user could choose for a model that has this
        // much, or 0 when there is none or when that isn't up to the user.
        std::function<int(const QString &model, int context)> larger = {};
        // What the server's own list says of a model by now.
        std::function<AiModel(const QString &model)> about = {};
    };
    explicit ChatEngine(const Options &options, QObject *parent = nullptr);

    Manner manner() const override;
    void setPointing(bool may) override { m_options.points = may; }
    bool goOnWith(const Choice &next) override;

protected:
    QString service() const override;
    QString model() const override { return m_options.model; }
    bool local() const override { return m_options.local; }
    // Looking at a picture is most of the wait on a PC's own hardware.
    int mostPictures() const override { return m_options.local ? 1 : HttpEngine::mostPictures(); }
    int keptPictures() const override { return m_options.local ? 1 : HttpEngine::keptPictures(); }
    QString tooLong() const override;
    // One that thinks first needs some of it for that.
    int room() const override { return !m_native ? 0 : m_options.profile.direct ? m_options.profile.context : m_options.profile.context * 7 / 8; }
    void authorize(std::function<void(const QString &, const QString &)> done) override;
    // A server of the user's own says so itself when it wants one.
    bool needsKey() const override { return QStringList{"openrouter", "mistral", "gemini"}.contains(m_options.provider); }
    QUrl endpoint() const override;
    void dress(QNetworkRequest *request, const QString &secret) const override;
    QJsonObject body() const override;
    EventStream::Format format() const override { return m_native ? EventStream::Lines : EventStream::Events; }
    void begin() override;
    void read(const EventStream::Event &event) override;
    void closed() override;
    void heat() override;
    QJsonObject opening() const override;

private:
    AiModel about() const { return m_options.about ? m_options.about(m_options.model) : AiModel(); }

    // A tool call as it comes in, whole or in pieces.
    struct Piece {
        int index = -1;
        QString id;
        QString name;
        QString arguments;
        QJsonObject extra;
        bool whole = false;
    };

    // What every request to Ollama has in common. Were it to differ in one of
    // them, the model would be loaded all over again.
    QJsonObject native(const QJsonArray &messages) const;
    bool isStuck() const;
    QString thoughtsField() const { return m_native ? "thinking" : "reasoning_content"; }
    QJsonArray messages() const;
    QJsonObject userMessage(const QString &text, const QList<Picture> &pictures) const;
    QJsonObject answerMessage(const Entry &entry) const;
    QJsonArray toolList() const;
    void addPiece(const QJsonObject &piece);
    void addReasoning(const QJsonArray &details);
    void write(const QString &text);
    QString withoutThoughts(const QString &text);
    bool mayBeCall(const QString &text) const;
    QList<Call> callsIn(const QString &text) const;
    bool wantsToSeeOne() const;
    QString freshId(const QString &id);
    void wrapUp();

    Options m_options;
    bool m_native;

    QList<Piece> m_pieces;
    QString m_thoughts;
    bool m_ended = false;
    bool m_thinking = false;
    // The end of the text so far, when it may be the start of a tag.
    QString m_tail;
    // An answer that may turn out to be a tool call written as text isn't shown yet.
    QString m_held;
    bool m_holding = true;
    int m_ids = 0;
};
