#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <memory>

// A WebRTC connection over which somebody's voice comes in, the way OpenAI's live
// voices do. What goes back is only silence: the other side keeps time by it.
//
// libdatachannel works on threads of its own. This is used on one thread, tells
// everything there, and tells nothing any more once it is gone.
class SoundLink : public QObject {
    Q_OBJECT

public:
    static constexpr int rate = 48000; // One channel of 16-bit samples.

    // Whether Omargo was built with the libraries this takes.
    static bool isBuiltIn();

    explicit SoundLink(QObject *parent = nullptr);
    ~SoundLink() override;

    // Comes back as offered(), for the other side to answer.
    void offer();
    void accept(const QString &answer);
    // Whether what comes in counts. It is thrown away unheard until it does.
    void listen(bool on);

signals:
    void offered(const QString &description);
    // The next 20 ms or so, and whether there is anything in it to hear.
    void heard(const QByteArray &samples, bool loud);
    // It couldn't be made, or it is gone.
    void lost();

private:
    struct Line;
    std::shared_ptr<Line> m_line;
};
