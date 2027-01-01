#pragma once

#include <QMap>

#include "httpengine.h"

// OpenAI's Responses API, paid for by an API key or by the user's own ChatGPT
// plan. A plan allows fewer settings and nothing kept at OpenAI, so both work
// like that: the conversation is sent whole each time, with the model's
// reasoning in it as a sealed parcel.
class ResponsesEngine : public HttpEngine {
    Q_OBJECT

public:
    struct Options {
        QUrl address; // https://api.openai.com/v1
        QString model;
        bool plan = false; // Through Sign in with ChatGPT.
        // OpenAI's fast mode: sooner done, and it uses up a plan 2 to 2.5 times
        // as quickly. Where OpenAI has none, the usual speed will do.
        bool fast = false;
    };
    // Answers with the key, or with a plan's access token as it is right now, or with why there is none.
    using Token = std::function<void(std::function<void(const QString &token, const QString &error)>)>;
    // Hears which access token was turned down, so that the next one is new.
    using Refused = std::function<void(const QString &token)>;
    ResponsesEngine(const Options &options, Token token, QObject *parent = nullptr, Refused refused = {});

    void reset() override;
    bool goOnWith(const Choice &next) override;

protected:
    QString service() const override { return m_options.plan ? "ChatGPT" : "OpenAI"; }
    QString model() const override { return m_options.model; }
    // A plan's token lasts an hour, and the next one comes from another server.
    void heat() override;
    void authorize(std::function<void(const QString &, const QString &)> done) override;
    QUrl endpoint() const override { return under("/responses"); }
    void dress(QNetworkRequest *request, const QString &secret) const override;
    QJsonObject body() const override;
    void begin() override;
    void read(const EventStream::Event &event) override;
    Trouble explain(const ServerError &error) const override;

private:
    QJsonArray input() const;
    void wrapUp(const QJsonObject &response);

    Options m_options;
    Token m_token;
    Refused m_refused;
    QString m_given;
    mutable QString m_turnedDown;
    // Tells OpenAI which requests share their beginning, so it needn't read it again.
    QString m_conversation;
    // What the answer consists of, by its place in it.
    QMap<int, QJsonObject> m_items;
    QString m_refusal;
    // OpenAI turned fast mode down here, so it isn't asked for again.
    mutable bool m_noFast = false;
};
