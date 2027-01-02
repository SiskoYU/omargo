#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QUrl>

#include <functional>

#include "instant.h"
#include "jsonrequests.h"

class LocalDecider;
class Secrets;
class Settings;

// A small model that writes nothing and only picks from a list: Gemini Decision of
// Google, Jev of TypeSafe, or one on this PC, see LocalDecider. It is asked whether something that Instant doesn't know is
// still one plain thing to do with an app, a window or a workspace: "I need something to
// draw with". That takes a tenth of a second, where the AI takes seconds, and next to no
// money. Whatever it picks was on the list, so there is nothing it can make up.
//
// What is said goes to that company, with the names of the apps on this PC and of those
// that are open. No titles, no pictures. It is off until the user picks one. With the one on
// this PC nothing goes anywhere.
//
// Gemini Decision can also look at a picture of the screen, and say whether what was asked
// is done, which part of it isn't, or whether what is waited for has come up. That is off as
// well until the user turns it on, for then what is on the screen goes to Google too.
class Decider : public QObject {
    Q_OBJECT
    // Whether the one in use has its key, or works when it is the one on this PC.
    Q_PROPERTY(bool hasKey READ hasKey NOTIFY changed)
    // Whether pictures of the screen go to it. Nothing may say that they stay here then.
    Q_PROPERTY(bool mayLook READ mayLook NOTIFY changed)
    // Why it doesn't work, or empty.
    Q_PROPERTY(QString trouble READ trouble NOTIFY changed)
    // What came of the last test, or empty.
    Q_PROPERTY(QString outcome READ outcome NOTIFY changed)
    Q_PROPERTY(bool testing READ testing NOTIFY changed)
    // How it is with the one on this PC, as a word and as a sentence for the user.
    Q_PROPERTY(QString hereState READ hereState NOTIFY changed)
    Q_PROPERTY(QString hereSays READ hereSays NOTIFY changed)

public:
    struct Places {
        QUrl gemini{"https://generativelanguage.googleapis.com/v1beta/decisions"};
        QUrl jev{"https://api.typesafe.ai/v1/systemone"};
        int within = 900; // Milliseconds. After that the AI is sooner done with it.
        int soon = 600; // For something said in the middle of a task, which waits for it.
    };
    struct Answer {
        // Invalid when it is for the AI: it is something else, or not sure enough.
        Instant::Command command;
        QString why; // For the debug log.
        // Whatever it is about, it plainly is something for the assistant to do. Likely is
        // enough to ask the AI, which weighs that itself, and not to do anything by it.
        bool isOrder = false, isLikelyOrder = false;
        bool isTalk = false; // It most likely is for somebody else, or for nobody.
    };
    using Done = std::function<void(const Answer &answer)>;
    // What it sees on the screen, and all that it needs to know to judge that.
    struct Look {
        QString said, before; // What the user wants, and what they wanted before that.
        QStringList did; // What was done for it, from first to last, without what was typed.
        QByteArray picture;
        QString mimeType;
        QStringList parts; // Of what was said, for when it has to say which of them isn't right.
        bool closed = false; // The window that the last of it was done in has closed with that.
    };
    struct Seen {
        // Neither when it isn't sure enough, or didn't answer.
        bool done = false; // All of what they asked for, and there is nothing to tell them.
        bool there = false; // What the last step sets off has come up.
        QString why; // For the debug log.
        // The parts that plainly went wrong, and those that plainly aren't there. A part that
        // the picture can't tell anything about is in neither.
        QStringList wrong, missing;
    };

    Decider(Settings *settings, Secrets *secrets, QObject *parent = nullptr);
    Decider(Settings *settings, Secrets *secrets, const Places &places, QObject *parent = nullptr);

    bool hasKey() const;
    QString trouble() const { return m_trouble; }
    QString outcome() const { return m_outcome; }
    bool testing() const { return m_testing; }
    // AndTest: once it is kept.
    Q_INVOKABLE void setKey(const QString &key, bool andTest = false);
    Q_INVOKABLE void removeKey();
    // Whether it answers, and how fast, with a sentence and apps that are made up.
    Q_INVOKABLE void test();

    // The one on this PC, which is an object of its own.
    LocalDecider *here() const { return m_here; }
    QString hereState() const;
    QString hereSays() const;
    Q_INVOKABLE void fetchHere();
    Q_INVOKABLE void stopFetchingHere();

    // Somebody begins to talk, so it may be needed in a moment.
    void warmUp();
    // Whether it makes sense to ask it about this.
    bool isFor(const QString &said) const;
    // Answers once, right away when it was asked the same just before. Windows: those it
    // may know of, the one in front first.
    void ask(const QString &said, Apps &apps, const QList<Window> &windows, const Done &done);

    // Whether it may look at the screen, and can.
    bool looks() const;
    // The same, also while it rests.
    bool mayLook() const;
    // Within: milliseconds.
    void look(const Look &at, int within, const std::function<void(const Seen &seen)> &done);

    // Whether it may be asked about what is on the screen in words, and can.
    bool picks() const;
    // Which of these controls the AI means by a name that none of them has exactly, by its
    // place in the list: -1 when it isn't sure.
    void pick(const QString &said, const QString &name, const QStringList &controls, const std::function<void(int which, const QString &why)> &done);
    // The same for the buttons below a question of an app, when what they said is none of them
    // in so many words: "throw my edits out" below "Save changes?". Asks: what the app says.
    void answers(const QString &said, const QString &asks, const QStringList &buttons, const std::function<void(int which, const QString &why)> &done);

    // What somebody means by something they say while a task of theirs runs.
    enum class Meant {
        Unsure, // For the AI to find out.
        Stop, // The task as a whole.
        Correct, // What is about to be done for it isn't right any more.
        Add, // To this task, or something for after it.
        HowFar, // They only want to know how it goes.
        Talk, // It is for somebody else.
    };
    // Task: what they asked for. Answers once, and by then the task may be over.
    void sort(const QString &task, const QString &said, const std::function<void(Meant meant, const QString &why)> &done);
    static Meant meant(const QJsonObject &answers, QString *why = nullptr, double enough = 0.7, double enoughToStop = 0.9);

    // What it has to pick from, by the names of the questions.
    static QJsonObject questions(Apps &apps, const QList<Window> &windows);
    // What comes of what it picked.
    static Answer read(const QJsonObject &answers, Apps &apps, const QList<Window> &windows, double enough = 0.75, double enoughToClose = 0.9);
    static Seen saw(const QJsonObject &answers, const QStringList &parts = {}, bool closed = false);
    // "Put the days in column A, and then a temperature for each in column B" has two parts.
    static QStringList partsOf(const QString &said);

signals:
    void changed();

private:
    // Which one the user picked, or empty.
    QString chosen() const;
    bool isHere() const { return chosen() == "local"; }
    // What its key is called, in the settings and in the keyring.
    static QString account(const QString &chosen) { return chosen + "-decision"; }
    void withKey(const std::function<void(const QString &key)> &done);
    void pickFrom(const QStringList &list, const QString &text, const QString &question, const std::function<void(int which, const QString &why)> &done);
    void post(const QString &key, const QString &said, const QStringList &open, const QJsonObject &questions, int within, const JsonRequests::Done &done);
    void send(const QString &key, const QString &state, const QJsonObject &questions, int within, const JsonRequests::Done &done);
    // Who deletes what this gives back gets no answer.
    QObject *askHere(const QString &state, const QJsonObject &questions, int within, const JsonRequests::Done &done);
    void tryHere(const std::function<void(bool right, int took, const QString &problem)> &done);
    // Says so when it is about the key or how often it may be asked.
    void noteTrouble(const JsonAnswer &reply);
    QString company() const;
    void endTest(const QString &outcome);
    void answer(const Answer &answer);
    void setTrouble(const QString &trouble);

    Settings *m_settings;
    Secrets *m_secrets;
    Places m_places;
    JsonRequests m_requests;
    LocalDecider *m_here;
    QPointer<QObject> m_asking;
    QString m_key, m_keyOf, m_trouble, m_outcome;
    bool m_testing = false;
    int m_test = 0;
    // The last one that was asked, and who still waits for it.
    QString m_asked;
    Answer m_answer;
    QList<Done> m_waiting;
    QElapsedTimer m_since, m_rests, m_blind, m_warm;
    bool m_busy = false;
    int m_round = 0, m_restsFor = 0, m_blindFor = 0, m_lateInARow = 0;
};
