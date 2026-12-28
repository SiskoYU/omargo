#pragma once

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QRect>
#include <QString>

#include "types.h"

class Binds;

// What the AI is told and may ask for, and the way back: its tool calls as
// Actions and Marks. All text here is for the model, except what is translated.
class Tools {
    Q_DECLARE_TR_FUNCTIONS(Tools)

public:
    static constexpr int mostSteps = 20;

    // The instructions; own are the user's, shortcuts those of the desktop, and
    // cookies what Settings has for them.
    static QString instructions(const QString &own, const QString &shortcuts = {}, const QString &cookies = {});
    static QJsonArray definitions();

    // The screen in words, to go with the picture: windows by a short number,
    // elements with where they are in the picture. A private window is there,
    // without its title.
    static QString describe(const Observation &seen, const QStringList &privateApps);

    // The steps in an "act" call. A step that makes no sense ends the list,
    // with what is wrong with it, for the model, in error.
    static QList<Action> actions(const QJsonObject &arguments, const Observation &seen, QString *error, const Binds *binds = nullptr);
    static QList<Mark> marks(const QJsonObject &arguments, const Observation &seen, QString *error);
    // The part of the desktop a "look" call asks to see closer, or nothing.
    static QRect area(const QJsonObject &arguments, const Observation &seen);

    // A step in a few words for the user: "Click “Save”". What is typed is
    // not in it.
    static QString inWords(const Action &action, const Observation &seen);
    // The same for the model.
    static QString report(const Action &action);
};
