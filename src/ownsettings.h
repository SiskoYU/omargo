#pragma once

#include <QCoreApplication>
#include <QString>
#include <QStringList>
#include <QVariantList>

class DebugLog;
class Providers;
class Settings;
class Speaker;
class Voice;

// The settings of Omargo itself that the user can change by saying so, whether
// that is understood without any AI (see Instant) or by the AI. Both ways find a
// setting here by its name, hear why it can't be, and change it.
//
// What makes Omargo safer or changes nothing about that is done at once. What
// lets it do or see more has a question with it, for the user to answer when the
// AI wants it, and so has the end of the debug log. The rest is only named, with
// where it is in the Settings window: which apps are private, keys, signing in,
// and agreeing to an AI that gets to see the screen.
class OwnSettings {
    Q_DECLARE_TR_FUNCTIONS(OwnSettings)

public:
    struct Parts {
        Settings *settings = nullptr;
        Providers *providers = nullptr;
        Speaker *speaker = nullptr;
        Voice *voice = nullptr;
        DebugLog *debug = nullptr;
    };
    struct Change {
        QString setting;
        QString value = {}; // As it is kept.
        QString say = {}; // To the user, once it is made: "GPT-6.2 Sol from now on".
        QString why = {}; // It can't be made.
        QString title = {}, detail = {}; // To ask the user first.
        bool already = false; // It is like that now.
        bool isPossible() const { return why.isEmpty(); }
    };

    explicit OwnSettings(const Parts &parts) : d(parts) {}

    // What there is to change, by the names that change() knows.
    static QStringList names();
    // For the model: the value can be anything that says which one is meant.
    Change change(const QString &setting, const QString &value) const;
    // Where the user follows what Omargo does. It is only for who says it in so many
    // words: the AI has nothing to do with it, and isn't told that there is such a thing.
    Change presentation(const QString &value) const;
    void make(const Change &change) const;
    // How each of them stands and what it can be, for the AI.
    QString described() const;

    // The models that fit best what the user calls one: "Sol", "the 6.1 Sol model".
    // Without a number that is the newest of that name, by the version in it. More
    // than one when they fit equally well.
    static QVariantList modelsCalled(const QString &said, const QVariantList &all);
    // What people call them by: "Sol" and "Terra".
    static QStringList kindsOf(const QVariantList &models);

private:
    Change ai(const QString &value) const;
    Change model(const QString &value) const;
    Change fastMode(const QString &value) const;
    Change answerAloud(const QString &value) const;
    Change voice(const QString &value) const;
    Change language(const QString &value) const;
    Change mark(const QString &words) const;

    Parts d;
};
