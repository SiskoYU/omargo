#pragma once

#include <QStringList>

struct Observation;

// What a program itself asks, such as "Save Document?" with a few buttons below it. Whoever
// says what one of those buttons says has given the answer, and it takes no AI to see which.
namespace Question {

// Whether the window in front is asking something. That it can be refused tells it from a
// toolbar: "Cancel", "No", "Don't Save".
bool isThere(const Observation &seen);

// The number of the button that is meant, or 0 when that isn't plain: what it is called, a
// yes or a no where there are just two ways, and what they say of work that isn't saved,
// however the program puts that.
int answeredWith(const Observation &seen, const QString &said);

// For who has to judge that: what the app says, and its buttons with their numbers.
struct Asked {
    QString text;
    QStringList names;
    QList<int> ids;
};
Asked asked(const Observation &seen);

} // namespace Question
