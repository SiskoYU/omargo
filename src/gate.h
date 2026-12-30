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
        // send, publish, delete, pay, install, signin (and out), access (for
        // another program, site or person), account (its passwords, keys and
        // codes), command, close, settings, private, unknown (a click on something
        // without a name), or step for everything else. And credentials, for what
        // is refused because it is a password.
        QString kind;
        QString title; // The question or the refusal, for the user: "Send this?"
        // What exactly, where: "Button “Send” in Thunderbird". It may quote
        // what is typed, so it is for the screen and never for a log.
        QString detail;

        // Whether a yes said aloud is enough. Money, access for somebody else, and
        // passwords and accounts take a hand: a voice may come from anywhere.
        bool canBeSaid() const { return kind != "pay" && kind != "access" && kind != "account"; }
    };
    struct Rules {
        QString confirm = "risky"; // or "always"
        QStringList privateApps;
        // The user's word on cookies: with "accept" that isn't asked again.
        QString cookies = QString();
        // Without this one window is closed at once, also when nobody said it that way.
        bool asksToClose = true;
    };
    struct Step {
        Action action;
        // What it lands on: the window, and the element when the tree has one.
        Window window;
        Element element;
        // The words found around the click in the picture itself, when read.
        QString seen;
        // Of those, what is written at the very place, or nearest to it when that
        // isn't close: see Reader::readAt(). That is what counts. And as much of it
        // as is certain enough to show somebody.
        QString at, clear;
        bool close = false;
        // All that can be read of a dialog around it, for what needsDialog().
        QString dialog;
        // That was tried, and nothing came of it in time. The button itself is in that
        // picture, so it doesn't mean that nothing is there.
        bool unread = false;
        // For keys and typing: what has the keyboard right now.
        Element focus;
        // What was typed since the last Enter, so that a command typed in
        // pieces is judged whole. typedAfter() keeps it up to date.
        QString typed;
        // The part of that the user was asked about already.
        QString agreed;
        // The menu or launcher over the windows that has the keyboard and gets
        // the clicks, by the name it gives itself: "omarchy-menu".
        QString overlay;
        // The user asked to sign in, in their own words, and here is where. Then
        // nobody has to ask whether to press the button for that.
        bool signsIn = false;
        // There is a field for a password in that window, so what is flagged as signing
        // in is that, and no page that lets another site in.
        bool besidePassword = false;
        // The user asked for this recording of the screen in their own words.
        bool recordsAsAsked = false;
        // And this very window to be closed. Most apps ask about what isn't saved.
        bool closesAsAsked = false;
        // The app has more windows open, which would go with this one when it quits.
        bool hasMore = false;
    };

    static Verdict judge(const Step &step, const Rules &rules);
    // Whether something is made there that can be looked over: a drawing, a text, a table.
    static bool isForMaking(const Window &window);
    // The same, for an app to draw in.
    static bool isForDrawing(const Window &window);
    // What the button says that agrees to it: "Sign in" to "Sign in?".
    static QString yesTo(const Verdict &question);
    // It is about work that isn't saved, and what is lost then doesn't come back.
    static bool losesWork(const Verdict &question);
    // Or about a draft, or what was changed since the last version.
    static bool throwsAway(const Verdict &question);
    // Whether to close every window there is.
    static Verdict closesAll();

    // Whether Enter in this field may well send what is in it.
    static bool sendsOnEnter(const Window &window, const Element &focus);

    // A window Omargo keeps its hands and eyes off.
    static bool isPrivate(const Window &window, const QStringList &privateApps);
    static bool isTerminal(const Window &window);
    // What people call the app: "Thunderbird" for org.mozilla.Thunderbird. Of a web
    // app that nobody has a name for it is the address.
    static QString nameOf(const Window &window);
    // The user asked to sign in where they were. It is still that site, as far as the
    // titles tell, and it is the one that they spoke of when they named one: "my
    // mail", for "log in to my mail".
    static bool isStillThere(const Window &before, const Window &now);
    static bool isAt(const QString &place, const Window &window);
    // Whether they named this app, or the site at this address, in what they said:
    // "log in to Folio", "log in bij de voorbeeld winkel" for www.voorbeeldwinkel.nl.
    static bool isNamed(const QString &said, const QString &place);
    // Whether what they call a window is this one: "the browser", "that drawing in Pinta".
    // Named says whether they called it anything, and not just "this".
    static bool isMeant(const QString &called, const Window &window, bool *named);
    // An "OK" says nothing by itself: what it agrees to stands around it, and
    // has to be in Step.seen for judge() to know. So for a step that presses one.
    static bool needsContext(const Step &step);
    // A "No" or a "Leave" that only the AI calls that. What is at the place itself counts,
    // and the question that it answers stands higher up.
    static bool needsDialog(const Step &step);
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
    // Bash: this is a terminal, with bash at its prompt, on a line that Omargo
    // had seen empty. Only there is it certain what Ctrl+U leaves of a line that
    // came from the history.
    enum Where { Anywhere, Terminal, Bash };
    static QString typedAfter(const QString &typed, const Action &action, Where where = Anywhere);
};
