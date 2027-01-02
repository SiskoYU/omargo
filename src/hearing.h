#pragma once

#include <QString>
#include <QStringList>

// The speech recognition that Omarchy has of its own from 4.7 on: a library with a model that
// needs no graphics card. It is no part of Omargo, so it is opened when it is there and nothing
// is missed when it isn't.
//
// It runs in a process of its own, `omargo hear`, that writes down one thing and ends. What
// breaks down in there ends that and not Omargo, its memory is gone when it is quiet, and an
// update of it counts from the next word on. It is talked to as Voxtype's own worker is.
namespace Hearing {

struct Files {
    QString library = QStringLiteral("/usr/lib/omarchy-speech/libomarchy-speech.so");
    QString model = QStringLiteral("/usr/share/omarchy-speech/speech.gguf");
    // It asks for this one as well, which tells when somebody talks. Omargo does that itself.
    QString detector = QStringLiteral("/usr/share/omarchy-speech/silero-vad.gguf");

    bool areHere() const;
};

// The languages it knows. It hears by itself which of them it is, and writes something in one
// of them for any other.
const QStringList &languages();
bool knows(const QString &language);

// "Uh, open the, um, browser" as "Open the, browser": this one writes down every sound.
// The language, when it is known: what is such a sound in one is a word in another.
QString withoutFillers(const QString &text, const QString &language = {});

// What `omargo hear` does: says READY, takes a number of samples and then those as floats,
// 16000 a second, and answers with a line of JSON. Arguments: the three files, and the
// language when it is known.
QStringList arguments(const Files &files, const QString &language);
int run(const QStringList &arguments);

} // namespace Hearing
