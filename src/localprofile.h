#pragma once

#include <QDate>
#include <QJsonObject>
#include <QList>
#include <QString>

#include <optional>

// How a model on a server of the user's own is asked to work. As it is made here
// it has the standard settings, which are the same for every model. Settings keeps
// one for each server and model, since what helps one of them ruins another.
struct LocalProfile {
    static constexpr int small = 8192, large = 16384, largest = 32768;
    // That is all there is to choose from; any other number is the standard one.
    static const QList<int> &sizes();
    static int size(int tokens) { return sizes().contains(tokens) ? tokens : large; }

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

    // What did best with this very model in Ollama on the PC of docs/local-models.md,
    // for whoever hasn't looked for the best on their own. Nothing for any other.
    static std::optional<LocalProfile> shipped(const QString &model);

    // What is left of it for a server that isn't Ollama. All that Omargo can ask of
    // those is the short list and the units of a place; the rest is up to who
    // started them.
    LocalProfile elsewhere() const;

    // The same server, however its address is written.
    static QString endpoint(const QString &address);
};

// What a comparison or a search said about pointing in a picture: which version of the model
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

// What a search for the best settings came to, for one version of a model.
struct FoundSettings {
    QString digest;
    LocalProfile profile;
    QDate on;
    // Of the made-up tasks, and those that took too long are among the wrong ones.
    int right = 0, of = 0, late = 0;
    double seconds = 0; // The median.
    // How many buttons it hit in the last pictures it got.
    int hits = 0, pictures = 0;
    int onCard = -1; // How much of the model was on the graphics card, in percent.

    static FoundSettings from(const QJsonObject &kept);
    QJsonObject kept() const;
    bool isThere() const { return on.isValid() && of > 0; }
    Calibration pointing() const { return {digest, profile, hits, pictures}; }
};
