#pragma once

#include <QMap>

#include "httpengine.h"

// Claude, through Anthropic's Messages API with the user's own key.
class AnthropicEngine : public HttpEngine {
    Q_OBJECT

public:
    struct Options {
        QUrl address; // https://api.anthropic.com
        QString model;
        QString key;
    };
    explicit AnthropicEngine(const Options &options, QObject *parent = nullptr);

    bool goOnWith(const Choice &next) override;

protected:
    QString service() const override { return "Claude"; }
    QString model() const override { return m_options.model; }
    void authorize(std::function<void(const QString &, const QString &)> done) override { done(m_options.key, {}); }
    QUrl endpoint() const override { return under("/v1/messages"); }
    void dress(QNetworkRequest *request, const QString &secret) const override;
    QJsonObject body() const override;
    void begin() override;
    void read(const EventStream::Event &event) override;

private:
    QJsonArray messages() const;
    void addTo(QJsonObject *block, const QJsonObject &delta);
    void wrapUp();

    Options m_options;
    // The answer's blocks by their index. A tool call's input comes as text.
    QMap<int, QJsonObject> m_blocks;
    QMap<int, QString> m_inputs;
    QString m_stopReason;
    QString m_explanation;
};
