#pragma once

#include "microphone.h"

// The default microphone, by way of PipeWire. While something plays, the sound
// of the speakers is taken out of it, so that a video isn't heard as the user.
class PipeWireMicrophone : public Microphone {
    Q_OBJECT

public:
    explicit PipeWireMicrophone(QObject *parent = nullptr);
    ~PipeWireMicrophone() override;

    void open(bool again = false) override;
    void close() override;
    bool playing() const override;
    void expectSound(bool expected) override;
    // Whether the sound of the speakers is being taken out right now.
    bool withoutEcho() const;

private:
    struct Private;
    Private *d = nullptr;
};
