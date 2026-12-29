#pragma once

#include <QJsonObject>
#include <QString>

// How a model on a server of the user's own is asked to work. Without a word from
// the user it is as Omargo always did it, whatever the model. Settings keeps one
// for each server and model, since what helps one of them ruins another.
struct LocalProfile {
    static constexpr int small = 8192, large = 16384;

    // No thinking aloud first, where the model can leave it.
    bool direct = false;
    // How many tokens of the conversation it holds.
    int context = large;
    // A plain request about one control goes out as a short list of controls,
    // without a picture, and with one tool.
    bool compact = false;
    // Positions go from 0 to 1000 along each side, rather than in pixels.
    bool normalized = false;
    // The likeliest answer every time, rather than one drawn with the chances its
    // maker chose for conversation. It makes for better numbers.
    bool steady = false;

    bool operator==(const LocalProfile &other) const {
        return direct == other.direct && context == other.context && compact == other.compact && normalized == other.normalized
            && steady == other.steady;
    }
    bool operator!=(const LocalProfile &other) const { return !(*this == other); }
    bool isUsual() const { return *this == LocalProfile(); }

    // As it is kept. Whatever isn't what it should be counts as unset.
    static LocalProfile from(const QJsonObject &kept);
    QJsonObject kept() const;

    // What measured best for this one, or what is safe to begin with. "measured"
    // says which of the two it is.
    static LocalProfile suggested(const QString &model, bool *measured = nullptr);

    // The same for a server that isn't Ollama. All that Omargo can ask of those is
    // the short list and the units of a place; the rest is up to who started them.
    static LocalProfile suggestedElsewhere(const QString &model);
    LocalProfile elsewhere() const;

    // The same server, however its address is written.
    static QString endpoint(const QString &address);
};

// What a comparison said about pointing in a picture: which version of the model
// it was, how it was asked, and how many it hit.
struct Calibration {
    QString digest;
    LocalProfile profile;
    int hits = 0, of = 0;

    static Calibration from(const QJsonObject &kept);
    QJsonObject kept() const;
    // It says something about this version, asked in this way.
    bool isAbout(const QString &version, const LocalProfile &profile) const;
    // And that was good enough to press where the model says.
    bool covers(const QString &version, const LocalProfile &profile) const;
};
