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

    // The whole label is a yes ("OK", "Continue") or a way back ("Cancel").
    static bool isYes(const QString &label);
    static bool isWayBack(const QString &label);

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
    // They have a word in common that isn't just "the" or "button".
    static bool overlap(const QString &one, const QString &other);

    // The words, without case, accents, look-alike letters or invisible ones.
    static QStringList words(const QString &label);

    // A label comes from the screen and may try to talk to the user, so this is
    // what may be shown of it: one line, no control or direction characters,
    // no quotes to break out of, and not too long.
    static QString shown(const QString &label, int longest = 60);
};
