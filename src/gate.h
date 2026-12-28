#pragma once

#include <QCoreApplication>
#include <QString>
#include <QStringList>

#include "types.h"

// Decides, in code, whether a step may go ahead. The model is never trusted
// with this: it reads whatever is on screen, and that may be written to fool it.
//
// Everything here is a pure function of what it is given, so every rule has a test.
class Gate {
    Q_DECLARE_TR_FUNCTIONS(Gate)

public:
    enum Answer { Go, Ask, Refuse };
    struct Verdict {
        Answer answer = Go;
        // send, publish, delete, pay, install, credentials, command, close,
        // settings, private, unknown (a click on something without a name),
        // or step for everything else.
        QString kind;
        QString title; // The question or the refusal, for the user: "Send this?"
        // What exactly, where: "Button “Send” in Thunderbird". It may quote
        // what is typed, so it is for the screen and never for a log.
        QString detail;
    };
    struct Rules {
        QString confirm = "risky"; // or "always"
        QStringList privateApps;
        // The user's word on cookies: with "accept" that isn't asked again.
        QString cookies = QString();
    };
    struct Step {
        Action action;
        // What it lands on: the window, and the element when the tree has one.
        Window window;
        Element element;
        // The words found around the click in the picture itself, when read.
        QString seen;
        // For keys and typing: what has the keyboard right now.
        Element focus;
        // What was typed since the last Enter, so that a command typed in
        // pieces is judged whole. typedAfter() keeps it up to date.
        QString typed;
        // The part of that the user was asked about already.
        QString agreed;
        // The menu or launcher over the windows that has the keyboard, by the
        // name it gives itself: "omarchy-menu".
        QString overlay;
    };

    static Verdict judge(const Step &step, const Rules &rules);

    // A window Omargo keeps its hands and eyes off.
    static bool isPrivate(const Window &window, const QStringList &privateApps);
    static bool isTerminal(const Window &window);
    // An "OK" says nothing by itself: what it agrees to stands around it, and
    // has to be in Step.seen for judge() to know. So for a step that presses one.
    static bool needsContext(const Step &step);
    // An Enter or a space, each of which may press something else than the last.
    static bool presses(const Action &action);
    // The keys of a step as they are written on them: "Ctrl+A", "Enter".
    static QString keyNames(const Action &action);
    // Words that name something hard to take back, in every language it knows:
    // "send", "verzenden", "supprimer"… Gives the kind, or an empty string.
    static QString riskIn(const QString &label);

    // Step.typed after an action went through: text adds up, Enter starts over,
    // and a key that changes the line in a way nobody can follow (an arrow, Tab,
    // the history) leaves a mark that judge() knows. Start with an empty one
    // when the keyboard goes to another window.
    static QString typedAfter(const QString &typed, const Action &action);
};
