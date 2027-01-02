#include "hearing.h"

#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QtEndian>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>
#include <unistd.h>
#include <vector>

namespace {

// Ten minutes. Omargo never asks for more than two.
constexpr quint32 mostSamples = 16000 * 600;

// The first of these is the one that says nothing by itself.
using Load = int (*)(const char *speech, const char *detector);
using Words = const char *(*)(const int16_t *sound, int samples, const char *language);

void say(FILE *to, const QByteArray &line) {
    std::fwrite(line.constData(), 1, size_t(line.size()), to);
    std::fputc('\n', to);
    std::fflush(to);
}

bool take(void *to, size_t size) { return std::fread(to, 1, size, stdin) == size; }

} // namespace

bool Hearing::Files::areHere() const {
    for (const QString &file : {library, model, detector})
        if (!QFileInfo(file).isReadable())
            return false;
    return true;
}

const QStringList &Hearing::languages() {
    static const QStringList all{"ar", "de", "el", "en", "es", "fr", "it", "ja", "ko", "nl", "pl", "pt", "vi", "zh"};
    return all;
}

bool Hearing::knows(const QString &language) { return languages().contains(language.section('-', 0, 0)); }

QString Hearing::withoutFillers(const QString &text, const QString &language) {
    // Some of these are words in another language, such as the "um" of "um fünf Uhr". It sets
    // the sound apart with commas, and the word it doesn't.
    static const QRegularExpression::PatternOptions options = QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption;
    static const QRegularExpression within(",\\s*(u+h+m*|u+m+|e+r+m+|e+h+m*|e+u+h+m*|ä+h+m*|ö+h+m*|h+m+)(?=[,.!?…]|$)", options);
    static const QRegularExpression first("(^|[.!?…]\\s+)(u+h+m*|u+m+|e+r+m+|e+h+m*|e+u+h+m*|ä+h+m*|ö+h+m*|h+m+)(?:[,.!?…]+\\s*|$)(\\p{L}?)", options);
    // But "um" is also one, and counting has commas as well: "um, dois, três".
    static const QRegularExpression counts("\\b(dois|duas|tr[êe]s|quatro|cinco|seis|sete|oito|nove|dez)\\b", options);
    if (language.section('-', 0, 0) == "pt" || (language.isEmpty() && counts.match(text).hasMatch())) {
        static const QRegularExpression one("\\bum\\b", options);
        // Something that no pattern here knows, until they have been at it.
        static const QString kept = QStringLiteral("\uE000");
        QStringList those;
        for (auto found = one.globalMatch(text); found.hasNext();)
            those << found.next().captured();
        QString clean = withoutFillers(QString(text).replace(one, kept), QStringLiteral("any"));
        for (const QString &that : std::as_const(those))
            clean.replace(clean.indexOf(kept), 1, that);
        return clean;
    }
    QString clean = text, before;
    // Two in a row leave another one at the beginning.
    while (clean != before) {
        before = clean;
        clean.remove(within);
        if (const QRegularExpressionMatch found = first.match(clean); found.hasMatch())
            clean.replace(found.capturedStart(), found.capturedLength(), found.captured(1) + found.captured(3).toUpper());
    }
    return clean.trimmed();
}

QStringList Hearing::arguments(const Files &files, const QString &language) {
    QStringList all{"hear", files.library, files.model, files.detector};
    if (!language.isEmpty())
        all << language;
    return all;
}

int Hearing::run(const QStringList &arguments) {
    // What the library has to say itself doesn't go between the answers.
    const int out = ::dup(STDOUT_FILENO);
    FILE *to = out < 0 ? nullptr : ::fdopen(out, "w");
    if (!to || ::dup2(STDERR_FILENO, STDOUT_FILENO) < 0)
        return 1;
    void *library = ::dlopen(arguments.value(0).toLocal8Bit().constData(), RTLD_NOW | RTLD_LOCAL);
    if (!library) {
        std::fprintf(stderr, "%s\n", ::dlerror());
        return 1;
    }
    const auto load = reinterpret_cast<Load>(::dlsym(library, "hear_load"));
    const auto words = reinterpret_cast<Words>(::dlsym(library, "hear_words"));
    if (!load || !words) {
        std::fputs("This version of Omarchy's speech recognition is one that Omargo doesn't know.\n", stderr);
        return 1;
    }
    if (!load(arguments.value(1).toLocal8Bit().constData(), arguments.value(2).toLocal8Bit().constData()))
        return 1;
    say(to, "READY");

    quint32 count = 0;
    // Nobody had anything to write down after all.
    if (!take(&count, sizeof count))
        std::_Exit(0);
    count = qFromLittleEndian(count);
    if (count == 0 || count > mostSamples)
        return 1;
    std::vector<float> floats(count);
    if (!take(floats.data(), count * sizeof(float)))
        return 1;
    std::vector<int16_t> sound(count);
    for (quint32 i = 0; i < count; ++i)
        sound[i] = int16_t(std::lrint(qBound(-32768.f, qFromLittleEndian(floats[i]) * 32768.f, 32767.f)));
    const QByteArray language = arguments.value(3).toLatin1();
    // Nothing at all is also what it gives when it only heard the beginning.
    const char *text = words(sound.data(), int(count), language.isEmpty() ? nullptr : language.constData());
    say(to, QJsonDocument(text ? QJsonObject{{"ok", true}, {"text", QString::fromUtf8(text)}} : QJsonObject{{"ok", false}}).toJson(QJsonDocument::Compact));
    // Its threads and its memory go with the process, and clearing them away first takes time.
    std::_Exit(text ? 0 : 1);
}
