#pragma once

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QRect>
#include <QString>

#include <functional>

#include "types.h"

class Binds;

// What the AI is told and may ask for, and the way back: its tool calls as
// Actions and Marks. All text here is for the model, except what is translated.
class Tools {
    Q_DECLARE_TR_FUNCTIONS(Tools)

public:
    static constexpr int mostSteps = 20;
    // Each of them goes to another field.
    static constexpr int mostTabs = 30;

    // The instructions; own are the user's, shortcuts those of the desktop, and
    // cookies what Settings has for them. Units are those the model writes
    // positions in; everything it reads about them has to agree. Points says
    // whether it may press at a position at all, and roomy whether there is room
    // for the rest of what Omargo can do: filling in a whole form, and looking out
    // for something. Apps is what the PC has, by name. Checks: after its answer it sees
    // its work once more, see lookOver().
    static QString instructions(const QString &own, const QString &shortcuts = {}, const QString &cookies = {}, Units units = Units::Pixels,
                                bool points = true, bool roomy = true, const QString &apps = {}, bool checks = false);
    // What it hears when it has answered and gets to see once more what it made. Closer:
    // the picture is of that part alone. And its answer when there is nothing to do.
    static QString lookOver(bool closer);
    static QString isRight() { return QStringLiteral("[right]"); }
    static QJsonArray definitions(Units units = Units::Pixels, bool roomy = true);

    // The screen in words, to go with the picture: windows by a short number,
    // elements with where they are in the picture. A private window is there,
    // without its title.
    static QString describe(const Observation &seen, const QStringList &privateApps, bool roomy = true);
    // A workspace by the number that the user knows it by, which on Omarchy goes
    // from 1 to 10 on each monitor.
    static QString workspaceName(const QString &workspace, int monitor, const QList<Monitor> &monitors);
    // Words from the screen between quotes, with nothing in them that could end
    // the block they are in.
    static QString quoted(const QString &words, qsizetype most);

    // The steps in an "act" call. A step that makes no sense ends the list,
    // with what is wrong with it, for the model, in error.
    static QList<Action> actions(const QJsonObject &arguments, const Observation &seen, QString *error, const Binds *binds = nullptr);
    // The parts of the whole task that such a call may name, for the user to see what
    // is still to come. Nothing when it doesn't, or when there is only one.
    static QStringList plan(const QJsonObject &arguments);
    static constexpr int mostParts = 8;
    // A text with tabs, for where those go from one field to the next.
    static QList<Action> atTabs(Action action);
    static QList<Mark> marks(const QJsonObject &arguments, const Observation &seen, QString *error);
    // What the `draw` tool draws over the screen: lines as with a pen, and a model in 3D. It
    // takes the place of what was there before, or goes on with that: then what has the name
    // of something there changes it, and only in what is said of it.
    struct Drawing {
        QList<Mark> marks;
        bool goesOn = false;
        QStringList changed; // What was there already and is different now.
        QStringList trouble; // What couldn't be drawn or taken away, while the rest was.
    };
    // What the AI goes by when a drawing goes on that was begun in another picture.
    struct Glance {
        const Observation *newest = nullptr; // Where something goes is in the measure of this one.
        bool came = false; // What moved is in there by now: then so is what the AI draws at it.
        bool aside = false; // It isn't on the screen, so it is in no picture.
    };
    static Drawing drawing(const QJsonObject &arguments, const Observation &seen, const QList<Mark> &before, QString *error, const Glance &glance);
    static Drawing drawing(const QJsonObject &arguments, const Observation &seen, const QList<Mark> &before, QString *error) { return drawing(arguments, seen, before, error, Glance()); }
    // Whether a `draw` call says where something is or goes, in the picture it was written for.
    static bool goesByPicture(const QJsonObject &arguments);
    // For the AI, where in that measure it is by then what moved since it was drawn.
    static QString whereItWent(const QList<Mark> &drawn, const Observation &measure, const QDateTime &taken);
    // Some of what moved is in this picture.
    static bool cameInto(const QList<Mark> &drawn, const Observation &seen);
    // What is in it, by name.
    static QStringList named(const QList<Mark> &drawn);
    // What a "tell_when" call asks to look out for.
    struct Errand {
        QStringList done, failed; // The words for either.
        QString say; // To the user, when it is done.
        Window window; // Invalid: the one in front.
        bool ends = false; // It asks to look out for nothing any more.
    };
    static Errand errand(const QJsonObject &arguments, const Observation &seen, QString *error);
    // The part of the desktop a "look" call asks to see closer, or nothing.
    static QRect area(const QJsonObject &arguments, const Observation &seen);

    // Whether a field holds what it was filled in with. One that writes a phone
    // number or an amount its own way still does. When only the beginning could be
    // read, it is about that, and begins says so.
    static bool holds(const Element &field, const QString &expected, bool *begins = nullptr);

    // A step in a few words for the user: "Click “Save”". What is typed is
    // not in it.
    static QString inWords(const Action &action, const Observation &seen);
    // The one or two steps after this one in the same call, for the user to see what
    // is next. They still have to happen, so only what is on a list of its own gets
    // words, and the rest is left out: names of buttons and fields, of apps and of
    // keys, but nothing that is typed, no title, address or file, and nothing about a
    // private app. Front is the window that has the keyboard now, and nameOf gives the
    // name of the app that a step opens, if that may be told.
    static QStringList upcoming(const QList<Action> &steps, qsizetype current, const Observation &seen, const Window &front, const QStringList &privateApps,
                                const std::function<QString(const QString &)> &nameOf);
    // The same for the model.
    static QString report(const Action &action);
};
