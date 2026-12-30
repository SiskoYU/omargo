#pragma once

#include <QString>
#include <QStringList>

// What the words on a button mean, in every language Omargo knows. This is the
// part of the Gate that reads; the Gate decides.
class Labels {
public:
    enum Topic {
        None,
        Delete,
        Discard, // Work that isn't saved.
        Pay,
        Publish,
        Send,
        Uninstall,
        Install,
        Account, // Passwords, keys and other ways in.
        Access, // Letting somebody or something in: "Allow", "Authorize".
        SignIn, // And out.
        Command,
        Settings,
        Power,
        Close,
        Agree, // To terms.
        Commit, // Final in some other way: "Confirm", "Cancel subscription".
    };
    // Where the words come from, which decides how much a word in the middle of
    // a long text weighs.
    enum Origin {
        Plain, // Nothing known, or a link.
        Button, // All of it says what pressing does.
        Row, // A line in a list, a heading, a text: often somebody's own words.
        Picture, // Read from the screen: it may be several buttons in a row.
    };

    static Topic topic(const QString &label, Origin origin = Plain);
    // A question or warning whose "OK" is as risky as what it asks about:
    // "These 14 files will be deleted".
    static Topic warning(const QString &text);
    // The same text without a "Reset" that stands between "Help" and "Cancel", as in every
    // dialog of LibreOffice: that is what another button does.
    static QString withoutResetButton(const QString &text);

    // The words that make it that, without what else was read around them: "Delete"
    // in "vie marks <n Block Delete we". A whole sentence stays whole, for whoever
    // has to know what is asked. Empty when there are none.
    static QString telling(const QString &text, Topic topic);
    // The same for a yes, which needs all of it: "Delete 14 files?", and not only
    // "Delete". For as far as it can be read.
    static QString tellingAll(const QString &text, Topic topic);
    // The question or the warning that stands in a text, when it is about something
    // risky: "Delete this repository?" over a button that says "Get rid of it". Loose
    // words don't count, since those are on other buttons.
    static QString askedIn(const QString &text);
    // An amount of money in it: "€49.00".
    static QString amountIn(const QString &text);

    // What a label about signing in is about: "Log in" and nothing more, "Log in to
    // Folio", which may be another place than this, "Log out", "Create account", or
    // a way in that tells one company about another, such as "Sign in with Google".
    enum Signing { NotSigning, SigningIn, SigningInSomewhere, SigningOut, SigningUp, SigningInWith };
    static Signing signing(const QString &label);

    // The whole label is a yes ("OK", "Continue", "Yes, I'm sure") or a way back ("Cancel").
    static bool isYes(const QString &label);
    // A yes in so many words. A "Continue" goes on, whatever was asked.
    static bool saysYes(const QString &label);
    static bool isWayBack(const QString &label);
    // It begins with what every app has a button for that harms nothing: "New", "Reply".
    static bool isEveryday(const QString &label);

    // A no and nothing more, and what goes away from a page or an app: "Leave", "Close tab".
    static bool isNo(const QString &label);
    static bool isLeaving(const QString &label);
    // It speaks of keeping work, as in "Save" and "Don't save". What is "Saved" is done.
    static bool saysSave(const QString &label);
    // It asks whether to: "Save changes to Letter?" A no loses them there, and a yes
    // doesn't. In "Leave without saving?" it is the other way around.
    static bool asksToSave(const QString &text);
    // Whether that is what a yes answers, and not a question after it.
    static bool savesWithYes(const QString &text);
    static QString tellingSave(const QString &text);
    // Work would be lost, as in "Changes you made may not be saved".
    static bool saysUnsaved(const QString &text);
    // What says that work is lost when this is pressed: a "No" to the question whether to
    // save, or a "Leave" beside a warning. Empty when nothing does.
    static QString tellingLoss(const QString &label, const QString &text);

    // A word of this sort is in it.
    static bool saysTrash(const QString &label);
    static bool saysSearch(const QString &label);
    static bool saysMessage(const QString &label);
    static bool saysPassword(const QString &label);
    static bool saysCode(const QString &label);
    static bool saysCard(const QString &label);
    static bool saysButton(const QString &label);

    // Every word of label is in text, give or take a letter misread.
    static bool isWithin(const QString &label, const QString &text);
    // Two readings of one line, give or take a letter in five. Never when a number differs.
    static bool readsTheSame(const QString &one, const QString &other);
    // The words of phrase are in text: whole, next to each other and in that order.
    static bool says(const QString &text, const QString &phrase);
    // The same, and it is so by now: "Export complete" is in "Export complete (3
    // files)", but not in "45%: export complete" or "0 failed".
    static bool saysByNow(const QString &text, const QString &phrase, bool ofAll = true);
    // A name as it counts for who names it: "Save As…" is "save as".
    static QString plainName(const QString &name);
    // They have a word in common that isn't just "the" or "button".
    static bool overlap(const QString &one, const QString &other);

    // The words, without case, accents, look-alike letters or invisible ones.
    static QStringList words(const QString &label);

    // A label comes from the screen and may try to talk to the user, so this is
    // what may be shown of it: one line, no control or direction characters,
    // no quotes to break out of, and not too long.
    static QString shown(const QString &label, int longest = 60);
};
