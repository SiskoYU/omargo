#pragma once

#include <QCoreApplication>
#include <QList>
#include <QString>

#include "apps.h"
#include "binds.h"
#include "learned.h"
#include "types.h"

// Requests plain enough to do without any AI: "open firefox", "ga naar
// werkruimte 3", "close this window", "volume up". They take milliseconds, and
// nothing leaves the PC.
class Instant {
    Q_DECLARE_TR_FUNCTIONS(Instant)

public:
    struct Command {
        // Open has the id of an app or a full address as its text. Focus has
        // the address of a window, or "workspace:3", "workspace:+1" and
        // "workspace:-1", which count within the monitor that has the focus.
        // Scroll points at the middle of the window in use.
        QList<Action> actions;
        QString say; // What to show: "Opening Firefox"
        // For Omargo itself: stop, hide, settings, clear. Or what is no key and
        // no window, but the desktop's own: fullscreen, lock, screenshot.
        QString own;
        // What the user called the thing that is opened or gone to.
        QString name = QString();
        bool isValid() const { return !actions.isEmpty() || !own.isEmpty(); }
    };

    // Only an exact fit counts. Anything with more to it ("open firefox and
    // search for…") is for the AI, so this answers with an invalid command.
    static Command match(const QString &request, Apps &apps, const QList<Window> &windows, const Learned *learned = nullptr, const Binds *binds = nullptr);
    // What "open firefox and search for boats" begins with, when that is
    // opening something: it can be done while the rest still has to be thought
    // about. A window that is there already is gone to.
    static Command ahead(const QString &request, Apps &apps, const QList<Window> &windows, const Learned *learned = nullptr);
    // The name in a request that is only to open something: "open the notes".
    static QString named(const QString &request);
    // What to press in "press Save", "click on the Undo button" and "klik op
    // Opslaan". Nothing when that is a key, such as Enter.
    static QString pressed(const QString &request);

    // What is said to Omargo while it listens or works, and nothing else with it.
    enum class Word {
        None,
        Stop, // What it is doing.
        Deaf, // Listening.
        Wait,
        GoOn,
        Yes,
        No,
        Filler, // "Okay", "thanks": nothing to do anything with.
    };
    static Word word(const QString &said);
    // Omargo is called by its name first: "Omargo, open the mail".
    static bool isAddressed(const QString &said);
    // "No, the other one", "nee, doe dat niet".
    static bool beginsWithNo(const QString &said);
    // The end of it promises more: "open the browser and", "put it in the".
    static bool isUnfinished(const QString &said);
};
