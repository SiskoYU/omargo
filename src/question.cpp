#include "question.h"

#include "instant.h"
#include "labels.h"
#include "types.h"

#include <algorithm>

namespace {

using Buttons = QList<const Element *>;

// Those of the question, without what is on every window or only explains it.
Buttons buttonsOf(const Observation &seen) {
    static const QStringList around{"help", "close", "minimize", "minimise", "maximize", "maximise", "restore", "hilfe", "aide", "ayuda", "aiuto", "ajuda"};
    Buttons all;
    for (const Element &element : seen.elements)
        if (element.role == "button" && element.enabled && !element.name.trimmed().isEmpty() && !around.contains(Labels::plainName(element.name)))
            all << &element;
    return all;
}

bool isDiscard(const Element *button) { return Labels::topic(button->name, Labels::Button) == Labels::Discard; }
bool isRefusal(const Element *button) { return Labels::isWayBack(button->name) || Labels::isNo(button->name) || isDiscard(button); }

// The only one, or none.
template<typename Fits> const Element *onlyOne(const Buttons &buttons, const Fits &fits) {
    const Element *found = nullptr;
    for (const Element *button : buttons)
        if (fits(button)) {
            if (found)
                return nullptr;
            found = button;
        }
    return found;
}

// What the app says itself, for as far as it says so.
QString textOf(const Observation &seen) {
    QStringList all{seen.window.title};
    for (const Element &element : seen.elements)
        if (element.role == "text" || element.role == "heading")
            all << element.name;
    return all.join('\n');
}

} // namespace

bool Question::isThere(const Observation &seen) {
    if (!seen.isValid() || !seen.complete || !seen.overlay.isEmpty())
        return false;
    const Buttons buttons = buttonsOf(seen);
    if (buttons.size() < 2 || std::none_of(buttons.begin(), buttons.end(), isRefusal))
        return false;
    // Many apps draw it in their own window, and then there is little else that can be used.
    // A form with a "Cancel" below it has fields.
    constexpr qsizetype few = 6;
    return seen.window.floating || (buttons.size() <= few && std::none_of(seen.elements.begin(), seen.elements.end(), [](const Element &element) { return element.editable; }));
}

int Question::answeredWith(const Observation &seen, const QString &said) {
    if (!isThere(seen) || said.contains('?'))
        return 0;
    const Buttons buttons = buttonsOf(seen);
    const auto number = [](const Element *button) { return button ? button->id : 0; };
    if (const Element *named = onlyOne(buttons, [&said](const Element *button) { return Instant::saysButton(said, button->name); }))
        return named->id;

    const bool discards = std::any_of(buttons.begin(), buttons.end(), isDiscard), asksToSave = Labels::asksToSave(textOf(seen));
    if (const Instant::Saving saving = Instant::saving(said); saving != Instant::Saving::Unsaid) {
        const bool leaves = saving == Instant::Saving::Leave;
        // Where to, or as what, is more than a button knows.
        if (!leaves && Instant::saysWhereToSave(said))
            return 0;
        if (discards)
            return number(onlyOne(buttons, leaves ? isDiscard : [](const Element *button) { return Labels::saysSave(button->name) && !isDiscard(button); }));
        // "Save changes?" with a yes and a no.
        if (asksToSave && Labels::savesWithYes(textOf(seen)))
            return number(onlyOne(buttons, [leaves](const Element *button) { return leaves ? Labels::isNo(button->name) : Labels::saysYes(button->name); }));
        return 0;
    }

    // Beside "Don't Save" and "Cancel" a no can be either.
    if (buttons.size() != 2 || (discards && asksToSave))
        return 0;
    const Element *refuses = onlyOne(buttons, isRefusal);
    if (!refuses)
        return 0;
    const Instant::Word word = Instant::word(said);
    if (word == Instant::Word::No || Instant::isCancel(said))
        return refuses->id;
    return word == Instant::Word::Yes ? (buttons[0] == refuses ? buttons[1] : buttons[0])->id : 0;
}

Question::Asked Question::asked(const Observation &seen) {
    Asked all{textOf(seen), {}, {}};
    for (const Element *button : buttonsOf(seen)) {
        all.names << button->name;
        all.ids << button->id;
    }
    return all;
}
