#pragma once

#include <QCoreApplication>
#include <QList>
#include <QString>
#include <QVariantList>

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
        // For Omargo itself: stop, hide, settings, clear, setting, and bar, with away
        // or back as its value. Or what is no key and no window, but the desktop's
        // own: fullscreen, lock, screenshot, and record, with what Binds::Bind.own is
        // for it as its value.
        QString own;
        // What the user called the thing that is opened or gone to.
        QString name = QString();
        // "Undo that" points at something, where a bare "undo" is just the key.
        bool pointsBack = false;
        // Which setting of Omargo's own, and what it has to be: see OwnSettings.
        QString setting = QString(), value = QString();
        bool isValid() const { return !actions.isEmpty() || !own.isEmpty(); }
    };

    // Only when all of it is known. Anything with more to it ("open firefox and
    // search for…") is for the AI, so this answers with an invalid command.
    // Models: those of the AI in use, as Providers has them, for "switch to Sol".
    // Without a command bar "hide the bar" is about something else.
    static Command match(const QString &request, Apps &apps, const QList<Window> &windows, const Learned *learned = nullptr, const Binds *binds = nullptr,
                         const QVariantList &models = {}, bool hasBar = false);
    // What "open firefox and search for boats" begins with, when that is
    // opening something: it can be done while the rest still has to be thought
    // about. A window that is there already is gone to. Rest: what comes after it.
    static Command ahead(const QString &request, Apps &apps, const QList<Window> &windows, const Learned *learned = nullptr, QString *rest = nullptr);
    // The same of what somebody has said so far, who goes on talking.
    static Command meanwhile(const QString &soFar, Apps &apps, const QList<Window> &windows, const Learned *learned = nullptr, QString *rest = nullptr);
    // The first thing they say, or nothing for as long as nothing comes after it. After:
    // what does.
    static QString firstPart(const QString &said, QString *after = nullptr);
    // All that something came after, so without what they may be in the middle of.
    static QString finished(const QString &soFar);
    // The two of them in turn, when the next may be done while they still talk as well.
    static Command followedBy(const Command &first, const Command &next, Apps &apps, const QList<Window> &windows);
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
        Quiet, // What it reads out.
        Filler, // "Okay", "thanks": nothing to do anything with.
    };
    static Word word(const QString &said);
    // "Log that", which counts at any moment: it is about what just went wrong. Words:
    // how they put it. Rest: what they want besides, as in "log that, and no".
    struct Noted {
        QString words = QString(), rest = QString();
        bool isValid() const { return !words.isEmpty(); }
    };
    // Logging: the debug log is on, so what sounds like it counts as well. Busy: there is
    // a question or a wait, when "log that call in the sheet" can't be a task of its own.
    static Noted noted(const QString &said, bool logging, bool busy = false);
    // A yes to this question, and nothing more: "ga door", or "ja, verstuur maar"
    // when it asks whether to send. Saying what is to be done is one as well: "send it",
    // or what the button it is about is called, "nu inloggen". Any other word in it, and
    // it is no yes.
    static bool agrees(const QString &said, const QString &question, const QStringList &buttons = {});
    // What a button is called, and nothing more than the words people put around that: "don't
    // save", "press the Discard button, please".
    static bool saysButton(const QString &said, const QString &name);
    // What they say of work that isn't saved: "don't save", "nee, niet opslaan", "gooi maar
    // weg", or "save it", "bewaar het" and "don't throw it away". A question about it is
    // neither, and so is anything with more to it, except how or where to save.
    enum class Saving { Unsaid, Save, Leave };
    static Saving saving(const QString &said);
    // The same in the middle of more: "close the drawing and don't save it". The last counts.
    static Saving savingIn(const QString &said);
    // What is left of "close the app and don't save" without that, and how they said it. Empty
    // when there is no such part, or more than one.
    static QString withoutLeaving(const QString &said, QString *leaving);
    // "Save it as a picture", which takes more than pressing "Save".
    static bool saysWhereToSave(const QString &said);
    // "Gooi maar weg" can be about anything in the room, and this can't.
    static bool speaksOfSaving(const QString &said);
    // "I'm sure", once Omargo asked whether they are.
    static bool isSure(const QString &said);
    // Only "cancel", which is what the button beside such a question says.
    static bool isCancel(const QString &said);
    // Where to, in "log in to my mail": what comes after it, until the sentence goes on.
    static QString signInPlace(const QString &said);
    static bool beginsWithYes(const QString &said);
    // Omargo is called by its name first: "Omargo, open the mail".
    static bool isAddressed(const QString &said);
    // "No, the other one", "nee, doe dat niet", also behind its name.
    static bool beginsWithNo(const QString &said);
    // "Okay, type": the words to type are still to come.
    static bool announcesWords(const QString &said);
    // "What should I type?", in an answer of the AI.
    static bool asksForWords(const QString &answer);
    // The end of it promises more: "open the browser and", "put it in the", "okay, type".
    static bool isUnfinished(const QString &said);
    // Whether they ask to be signed in somewhere: "log in", "kun je even inloggen?".
    // Denied when they say not to, or that they do it themselves. Neither is a
    // question about it, nor a page with that name. The last they say of it counts.
    enum class SignIn { Unsaid, Asked, Denied };
    static SignIn signIn(const QString &said);
    // Whether they ask for a recording of the screen, and speak of a microphone or of
    // talking along with it.
    struct Recording {
        bool asked = false, denied = false, microphone = false;
        bool silent = false; // They want no microphone.
    };
    static Recording recording(const QString &said);
    // The same for closing one window, and what they call it: "this", "the browser".
    struct Closing {
        bool asked = false, denied = false;
        QString called;
    };
    static Closing closing(const QString &said);
    // There is a question in it that takes an answer, and not only "can you open it?"
    static bool wantsToKnow(const QString &said);
    // A short one about what was just done: "is that correct?", "did it work?"
    static bool asksWhetherRight(const QString &said);

private:
    // What match() is made of: what has to fit to the letter, and what only is about
    // windows, apps and workspaces, where people may talk around it.
    static Command plainly(const QString &said, Apps &apps, const QList<Window> &windows, const Learned *learned = nullptr, const Binds *binds = nullptr, const QVariantList &models = {}, bool hasBar = false);
    static Command aboutWindows(const QString &said, Apps &apps, const QList<Window> &windows, const Learned *learned, bool *named = nullptr);
    static QList<Command> inTurn(const QString &said, Apps &apps, const QList<Window> &windows, const Learned *learned, QString *rest = nullptr);
    static Command together(QList<Command> all);
};
