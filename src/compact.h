#pragma once

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

#include "types.h"

// The short way to a small model on this PC. A request that is plainly about one
// control goes out as a list of controls, without a picture, and with one tool
// that takes a number from it. What comes back is turned into an ordinary call of
// Tools, so it passes everything that any other call does.
//
// Whether a request is that plain is decided here, and only by what is certain:
// every part of it has to be understood. All else takes the usual way.
class Compact {
    Q_DECLARE_TR_FUNCTIONS(Compact)

public:
    enum Kind { None, Circle, Click, Type };

    struct Task {
        Kind kind = None;
        QString request;
        // The controls the model may choose from, by the numbers of this one
        // observation, and those among them that have a name the user said.
        QList<int> offered, meant;
        // What has to be typed, to the letter.
        QString text;
        // The one control they mean, when its full name was said and nothing is left
        // to choose. 0 leaves it to the model.
        int certain = 0;
        bool isValid() const { return kind != None; }
    };
    // most is how long the list may get, in characters.
    static Task match(const QString &request, const Observation &seen, const QStringList &privateApps, int most = 14000);

    static QString instructions();
    static QJsonArray definitions();
    static QString message(const Task &task, const Observation &seen);

    // What the model answered, as a call of "act" or "mark".
    struct Choice {
        QString tool;
        QJsonObject arguments;
        Element element;
        // Why it won't do, for the model.
        QString wrong;
        bool isValid() const { return wrong.isEmpty(); }
    };
    static Choice read(const QString &tool, const QJsonObject &arguments, const Task &task, const Observation &seen);
    // The same without a model, when that could only have said this. It takes a second
    // or more on this PC to say so.
    static std::optional<Choice> withoutModel(const Task &task, const Observation &seen);

    // What to tell the user once it is done.
    static QString said(Kind kind, const Element &element);
};
