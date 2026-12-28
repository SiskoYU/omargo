#include "instant.h"

#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

#include "gate.h"
#include "input.h"

namespace {

enum Wish {
    Stop, Hide, OpenSettings, Clear,
    CloseIt, FullScreen, LeaveFullScreen, NextWorkspace, PreviousWorkspace,
    Louder, Quieter, Mute, Play, Pause, NextTrack, PreviousTrack, Brighter, Dimmer, Screenshot, Lock,
    ScrollDown, ScrollUp, ScrollDownFar, ScrollUpFar, ToTop, ToBottom, Copy, Paste, Cut, Undo, Redo, Save, SelectAll
};

struct Phrases {
    Wish wish;
    const char *said;
};

// Whole requests, English and Dutch, as they are after plainRequest() and
// withoutFillers(). Something with two meanings isn't here: "next" may be the
// next song or the next step of what is being explained.
const Phrases phrases[] = {
    {Stop, "stop|stop it|stop that|cancel|cancel that|abort|halt|stoppen|stop ermee|stop daarmee|hou op|houd op|ophouden|annuleer|annuleren"},
    {Hide, "hide|hide yourself|hide omargo|close omargo|go away|verberg|verbergen|verberg je|verberg jezelf|verberg omargo|sluit omargo|ga weg"},
    {OpenSettings, "settings|open settings|show settings|omargo settings|open omargo settings|settings openen|instellingen|open instellingen|toon "
                   "instellingen|instellingen openen|instellingen van omargo|open instellingen van omargo|omargo instellingen"},
    {Clear, "clear|clear chat|clear conversation|new chat|new conversation|start new conversation|start over|wis|wissen|wis gesprek|gesprek "
            "wissen|leeg|leegmaken|nieuw gesprek|begin nieuw gesprek|opnieuw beginnen|begin opnieuw"},

    {CloseIt, "close window|close current window|close active window|sluit venster|venster sluiten|sluit huidige venster|sluit actieve venster"},
    {FullScreen, "fullscreen|full screen|window fullscreen|window full screen|go fullscreen|go full screen|enter fullscreen|enter full "
                 "screen|toggle fullscreen|toggle full screen|volledig scherm|schermvullend|venster volledig scherm|venster schermvullend|op "
                 "volledig scherm|venster op volledig scherm"},
    {LeaveFullScreen, "exit fullscreen|exit full screen|leave fullscreen|leave full screen|verlaat volledig scherm|volledig scherm "
                      "verlaten|volledig scherm uit|uit volledig scherm"},
    {NextWorkspace, "next workspace|go to next workspace|switch to next workspace|volgende werkruimte|ga naar volgende werkruimte|naar volgende "
                    "werkruimte|volgende werkblad|ga naar volgende werkblad"},
    {PreviousWorkspace, "previous workspace|go to previous workspace|switch to previous workspace|go back workspace|vorige werkruimte|ga naar "
                        "vorige werkruimte|naar vorige werkruimte|vorige werkblad|ga naar vorige werkblad"},

    {Louder, "volume up|up volume|louder|increase volume|raise volume|sound up|harder|geluid harder|volume harder|volume omhoog|geluid "
             "omhoog|muziek harder|music louder|music up"},
    {Quieter, "volume down|down volume|quieter|softer|decrease volume|lower volume|sound down|zachter|geluid zachter|volume zachter|volume "
              "omlaag|geluid omlaag|muziek zachter|music quieter|music down"},
    {Mute, "mute|unmute|mute sound|unmute sound|mute volume|unmute volume|sound off|sound on|dempen|demp|demp geluid|geluid dempen|geluid "
           "uit|geluid aan|mute audio|unmute audio"},
    {Play, "play|play music|resume|resume music|speel af|afspelen|muziek aan|speel muziek|speel muziek af|muziek afspelen|hervat muziek"},
    {Pause, "pause|pause music|stop music|pause video|stop muziek|pauze|pauzeer|pauzeren|pauzeer muziek|muziek pauzeren|pauzeer video|muziek "
            "uit|muziek stoppen"},
    {NextTrack, "next song|next track|skip song|skip track|play next song|play next track|volgende nummer|volgend nummer|volgende liedje|volgend "
                "liedje|speel volgende nummer|speel volgende nummer af|sla nummer over|nummer overslaan"},
    {PreviousTrack, "previous song|previous track|last song|play previous song|play previous track|vorige nummer|vorig nummer|vorige "
                    "liedje|vorig liedje|speel vorige nummer|speel vorige nummer af"},
    {Brighter, "brightness up|up brightness|increase brightness|raise brightness|brighter|screen brighter|helderder|scherm helderder|helderheid "
               "omhoog|verhoog helderheid|helderheid verhogen"},
    {Dimmer, "brightness down|down brightness|decrease brightness|lower brightness|dimmer|dim screen|screen dimmer|screen darker|scherm "
             "donkerder|dim scherm|scherm dimmen|helderheid omlaag|verlaag helderheid|helderheid verlagen"},
    {Screenshot, "screenshot|take screenshot|capture screen|screen shot|take screen shot|schermafbeelding|schermafdruk|neem screenshot|neem "
                 "schermafbeelding|screenshot nemen"},
    {Lock, "lock|lock screen|lock computer|lock pc|lock laptop|vergrendel|vergrendelen|vergrendel scherm|scherm vergrendelen|vergrendel "
           "computer|vergrendel pc|vergrendel laptop|computer vergrendelen"},

    {ScrollDown, "scroll down|scroll|page down|scroll bit down|scroll down bit|scroll down little|scroll naar beneden|scroll omlaag|scroll "
                 "beetje naar beneden|scroll beetje omlaag|scroll verder|naar beneden scrollen|omlaag scrollen|pagina omlaag"},
    {ScrollUp, "scroll up|page up|scroll bit up|scroll up bit|scroll up little|scroll naar boven|scroll omhoog|scroll beetje naar boven|scroll "
               "beetje omhoog|naar boven scrollen|omhoog scrollen|pagina omhoog"},
    {ScrollDownFar, "scroll down lot|scroll far down|scroll down more|scroll stuk naar beneden|scroll stuk omlaag|scroll ver naar beneden"},
    {ScrollUpFar, "scroll up lot|scroll far up|scroll up more|scroll stuk naar boven|scroll stuk omhoog|scroll ver naar boven"},
    {ToTop, "scroll to top|go to top|scroll all way up|scroll to top of page|go to top of page|scroll helemaal naar boven|ga helemaal naar "
            "boven|helemaal naar boven|scroll naar begin|scroll naar bovenkant|naar begin van pagina|ga naar begin van pagina"},
    {ToBottom, "scroll to bottom|go to bottom|scroll all way down|scroll to bottom of page|go to bottom of page|scroll helemaal naar "
               "beneden|ga helemaal naar beneden|helemaal naar beneden|scroll naar einde|scroll naar onderkant|naar einde van pagina|ga naar "
               "einde van pagina"},
    {Copy, "copy|copy that|kopieer|kopiëren|kopieren|kopieer dat"},
    {Paste, "paste|plak|plakken"},
    {Cut, "cut|knip|knippen"},
    {Undo, "undo|undo that|ongedaan|maak ongedaan|dat ongedaan|ongedaan maken"},
    {Redo, "redo|opnieuw uitvoeren"},
    {Save, "save|save file|save document|sla op|opslaan|bewaar|bestand opslaan|sla bestand op|document opslaan|sla document op"},
    {SelectAll, "select all|select everything|selecteer alles|alles selecteren"},
};

const QHash<QString, Wish> &wishes() {
    static const QHash<QString, Wish> all = [] {
        QHash<QString, Wish> found;
        for (const Phrases &some : phrases)
            for (const QString &said : QString::fromUtf8(some.said).split('|'))
                found.insert(said, some.wish);
        return found;
    }();
    return all;
}

// "Kun je Firefox openen, alsjeblieft?" says "firefox openen". Empty when it is
// a question after all, or more than one line.
QString plainRequest(const QString &request) {
    static const QRegularExpression before(
        "^(hey|hi|hello|ok|okay|oké|hoi|hé|hee|omargo|please|now|just|alsjeblieft|alstublieft|aub|svp|graag|nu|even|eens|maar"
        "|(can|could|would|will) you|(kun|kan|wil|zou|kunt|wilt) (je|jij|u)|i want you to|i'd like you to)\\b[\\s,]*",
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    static const QRegularExpression after(
        "[\\s,]+(please|now|for me|thanks|thank you|omargo|alsjeblieft|alstublieft|a\\.?u\\.?b|svp|graag|nu|even|eens|maar|voor mij|voor me"
        "|bedankt|dank je|dank je wel|dankjewel)$",
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    static const QRegularExpression asks("^(can|could|would|will|kun|kan|wil|zou|kunt|wilt)$", QRegularExpression::CaseInsensitiveOption);
    QString rest = request.trimmed();
    if (rest.size() > 100 || rest.contains('\n'))
        return {};
    rest = rest.simplified();
    bool question = false, asked = false;
    for (bool changed = true; changed;) {
        changed = false;
        while (!rest.isEmpty() && QString(".!?…").contains(rest.back())) {
            question |= rest.back() == '?';
            rest.chop(1);
            changed = true;
        }
        rest = rest.trimmed();
        // What is left has to say something: "now" and "please" alone don't.
        if (const auto match = before.match(rest); match.hasMatch() && match.capturedLength() < rest.size()) {
            asked |= asks.match(match.captured().section(' ', 0, 0)).hasMatch();
            rest = rest.mid(match.capturedLength());
            changed = true;
        }
        if (const auto match = after.match(rest); match.hasMatch() && match.capturedStart() > 0) {
            rest.truncate(match.capturedStart());
            changed = true;
        }
    }
    return question && !asked ? QString() : rest;
}

// "Turn the volume up" and "zet het volume omhoog" both say "volume up".
QString withoutFillers(const QString &request) {
    static const QSet<QString> fillers{"the", "a", "an", "my", "this", "de", "het", "een", "mijn", "dit", "deze", "turn", "make", "put",
                                       "zet", "zetten", "doe", "doen", "maak", "maken", "even", "eens"};
    QStringList words;
    for (const QString &word : request.toLower().split(' '))
        if (!fillers.contains(word))
            words << word;
    return words.join(' ');
}

int workspaceNumber(const QString &word) {
    static const QHash<QString, int> numbers{
        {"one", 1}, {"two", 2}, {"three", 3}, {"four", 4}, {"five", 5}, {"six", 6}, {"seven", 7}, {"eight", 8}, {"nine", 9}, {"ten", 10},
        {"een", 1}, {"één", 1}, {"twee", 2}, {"drie", 3}, {"vier", 4}, {"vijf", 5}, {"zes", 6}, {"zeven", 7}, {"acht", 8}, {"negen", 9},
        {"tien", 10}};
    const QString said = word.toLower();
    const int number = numbers.value(said, said.toInt());
    return number >= 1 && number <= 10 ? number : 0;
}

const char workspaceForm[] = "(?:the |de |het )?(?:workspace|werkruimte|werkblad|work space)(?: number| nummer)? (\\S+)$";

int workspaceIn(const QString &request) {
    static const QRegularExpression form(QString("^(?:(?:go|switch|change|move) to |ga naar |schakel (?:over )?naar |wissel naar |naar |open )?") + workspaceForm,
                                         QRegularExpression::CaseInsensitiveOption);
    return workspaceNumber(form.match(request).captured(1));
}

// "Move this window to workspace 3" and "zet dit venster op werkblad 3".
int workspaceForWindow(const QString &request) {
    static const QRegularExpression form(QString("^(?:move|send|put|bring|verplaats|zet|stuur|breng) (?:(?:this|it|that|the|dit|deze|dat|het|de|current|active|huidige|actieve) ?)*"
                                                 "(?:window |app |venster |raam |scherm )?(?:over )?(?:to |on |onto |in |naar |op )")
                                             + workspaceForm,
                                         QRegularExpression::CaseInsensitiveOption);
    return workspaceNumber(form.match(request).captured(1));
}

// "Open Firefox in workspace 3" as "open Firefox" and 3.
int workspaceAfter(QString *request) {
    static const QRegularExpression form(QString("^(.+?) (?:in|on|op|naar) ") + workspaceForm, QRegularExpression::CaseInsensitiveOption);
    const auto match = form.match(*request);
    const int number = workspaceNumber(match.captured(2));
    if (number)
        *request = match.captured(1);
    return number;
}

// The window the user is working in. None when nobody can tell.
Window current(const QList<Window> &windows) {
    for (const Window &window : windows)
        if (window.focused)
            return window;
    return {};
}

Action key(const char *keys) {
    Action action;
    action.type = Action::Key;
    action.keys = Input::parseCombination(keys);
    return action;
}

Action wentTo(const QString &window) {
    Action action;
    action.type = Action::Focus;
    action.window = window;
    return action;
}

Action opened(const QString &what) {
    Action action;
    action.type = Action::Open;
    action.text = what;
    return action;
}

Action scrolled(const Window &window, int notches) {
    Action action;
    action.type = Action::Scroll;
    action.position = QRectF(window.geometry).center();
    action.hasPosition = true;
    action.amount = notches;
    return action;
}

bool isSame(const QString &a, const QString &b) { return a.compare(b, Qt::CaseInsensitive) == 0; }

// The window of this app that was used last.
Window windowOf(const App &app, const QList<Window> &windows) {
    Window found;
    for (const Window &window : windows) {
        const bool belongs = isSame(window.appClass, app.windowClass) || isSame(window.appClass + ".desktop", app.id);
        if (belongs && (!found.isValid() || window.focusOrder < found.focusOrder))
            found = window;
    }
    return found;
}

// A window that isn't in the launcher, by the name of its app. Two kinds of
// windows with one name are a reason to ask, not to guess.
Window windowNamed(const QString &name, const QList<Window> &windows) {
    Window found;
    for (const Window &window : windows) {
        if (!isSame(window.appClass, name) && !isSame(window.appClass.section('.', -1), name))
            continue;
        if (found.isValid() && !isSame(found.appClass, window.appClass))
            return {};
        if (!found.isValid() || window.focusOrder < found.focusOrder)
            found = window;
    }
    return found;
}

// "Open the notes" and "go to the notes": what is meant, and which of the two.
struct Asked {
    QString name;
    bool goes = false;
};

Asked askedFor(const QString &said) {
    static const QRegularExpression start("^(?:open up|open|start up|start|launch|run|fire up)(?: even| eens| nu)* (.+?)(?: op)?$"
                                          "|^(.+?)(?: even| eens| nu)* (?:openen|starten|opstarten)$",
                                          QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression go("^(?:go to|switch to|switch over to|change to|jump to|visit|focus|ga naar|schakel over naar|schakel naar"
                                       "|wissel naar|spring naar|bezoek) (.+)$",
                                       QRegularExpression::CaseInsensitiveOption);
    if (const auto goes = go.match(said); goes.hasMatch())
        return {goes.captured(1), true};
    const auto opens = start.match(said);
    return {opens.captured(1) + opens.captured(2), false};
}

} // namespace

QString Instant::named(const QString &request) { return askedFor(plainRequest(request)).name; }

QString Instant::pressed(const QString &request) {
    static const QRegularExpression form("^(?:(press|hit|druk(?: even)? op)|(?:click|tap)(?: on)?|klik(?: even)?(?: op)?|tik(?: even)? op) (?:the |de |het )?(?:button |link |knop )?"
                                         "[\"'“‘]?(.+?)[\"'”’]?(?: button| link| knop)?$",
                                         QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression keys("^(.|.*\\+.*|f\\d+|enter|return|esc|escape|tab|space|spatie|spatiebalk|backspace|delete|del|insert|home|end"
                                         "|pause|print|caps ?lock|page ?(up|down)|(arrow |pijl(tje)? )?(up|down|left|right|omhoog|omlaag|links|rechts)( arrow)?"
                                         "|(ctrl|control|alt|shift|super)\\b.*)$",
                                         QRegularExpression::CaseInsensitiveOption);
    // "The first link" says where it is, not what it is called.
    static const QRegularExpression place("\\b(first|second|third|last|left|right|top|bottom|upper|lower|other|eerste|tweede|derde|laatste|linker|rechter|bovenste"
                                          "|onderste|andere) (button|link|knop)\\b",
                                          QRegularExpression::CaseInsensitiveOption);
    if (place.match(request).hasMatch())
        return {};
    const auto match = form.match(plainRequest(request));
    const QString name = match.captured(2);
    // "Click the link" is about a link, and not about a button called "Link".
    static const QRegularExpression kind("^(link|button|knop)$", QRegularExpression::CaseInsensitiveOption);
    if (kind.match(name).hasMatch())
        return {};
    return match.capturedLength(1) > 0 && keys.match(name).hasMatch() ? QString() : name;
}

Instant::Command Instant::ahead(const QString &request, Apps &apps, const QList<Window> &windows, const Learned *learned) {
    static const QRegularExpression parts("^(.{3,80}?)(?:\\s*[,;]\\s*(?:(?:and then|and|then|en dan|en daarna|en|dan|daarna)\\s+)?"
                                          "|\\s+(?:and then|and|then|en dan|en daarna|en|dan|daarna)\\s+)(?=\\S)",
                                          QRegularExpression::CaseInsensitiveOption);
    const auto first = parts.match(request.simplified());
    if (!first.hasMatch())
        return {};
    Command command = match(first.captured(1), apps, windows, learned);
    if (command.actions.size() != 1 || command.actions[0].type != Action::Open)
        return {};
    for (const App &app : apps.all())
        if (app.id == command.actions[0].text)
            // One more terminal is safe, and one that is there may be busy.
            if (const Window there = windowOf(app, windows); there.isValid() && !Gate::isTerminal(there))
                command = {{wentTo(there.address)}, tr("Going to %1").arg(app.name), {}, command.name};
    return command;
}

Instant::Command Instant::match(const QString &request, Apps &apps, const QList<Window> &windows, const Learned *learned, const Binds *binds) {
    QString said = plainRequest(request);
    if (said.isEmpty())
        return {};

    if (const int number = workspaceIn(said))
        return {{wentTo("workspace:" + QString::number(number))}, tr("Workspace %1").arg(number), {}};

    const Window window = current(windows);
    if (const int number = workspaceForWindow(said)) {
        Action move = wentTo(window.address);
        move.type = Action::MoveWindow;
        move.text = QString::number(number);
        return window.isValid() ? Command{{move}, tr("To workspace %1").arg(number), {}} : Command{};
    }
    // What is opened there, and not what is there already.
    if (QString what = said; const int number = workspaceAfter(&what)) {
        Command command = match(what, apps, windows, learned, binds);
        if (command.actions.size() != 1 || command.actions[0].type != Action::Open)
            return {};
        command.actions.prepend(wentTo("workspace:" + QString::number(number)));
        return command;
    }

    const QString plain = withoutFillers(said);
    static const QRegularExpression pointing("\\b(this|dit|deze)\\b", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression making("\\b(make|maak|maken)\\b", QRegularExpression::CaseInsensitiveOption);
    static const QSet<QString> bare{"hide", "verberg", "verbergen", "clear", "wis", "wissen", "leeg", "leegmaken", "lock", "vergrendel", "vergrendelen",
                                    "play", "resume", "speel af", "afspelen"};
    if ((bare.contains(plain) && pointing.match(said).hasMatch()) || (plain == "copy" && making.match(said).hasMatch()))
        return {};
    if (const auto found = wishes().constFind(plain); found != wishes().constEnd()) {
        const bool terminal = Gate::isTerminal(window);
        // Keys for a window need one to go to.
        const auto keys = [&](const char *combination, const QString &say) {
            return window.isValid() ? Command{{key(combination)}, say, {}} : Command{};
        };
        // Ctrl+C ends a program in a terminal, and Ctrl+S freezes it. What has no
        // safe key there is for the AI.
        const auto edit = [&](const char *combination, const char *inTerminal, const QString &say) {
            if (!terminal)
                return keys(combination, say);
            return *inTerminal ? keys(inTerminal, say) : Command{};
        };
        const auto scroll = [&](int notches, const QString &say) {
            return window.isValid() ? Command{{scrolled(window, notches)}, say, {}} : Command{};
        };
        switch (*found) {
        case Stop: return {{}, {}, "stop"};
        case Hide: return {{}, {}, "hide"};
        case OpenSettings: return {{}, {}, "settings"};
        case Clear: return {{}, {}, "clear"};
        case CloseIt: {
            if (!window.isValid())
                return {};
            Action close = wentTo(window.address);
            close.type = Action::CloseWindow;
            return {{close}, tr("Closing this window"), {}};
        }
        case FullScreen: return window.isValid() ? Command{{}, tr("Full screen"), "fullscreen"} : Command{};
        case LeaveFullScreen: return window.fullscreen ? Command{{}, tr("Leaving full screen"), "fullscreen"} : Command{};
        case NextWorkspace: return {{wentTo("workspace:+1")}, tr("Next workspace"), {}};
        case PreviousWorkspace: return {{wentTo("workspace:-1")}, tr("Previous workspace"), {}};
        case Louder: return {{key("XF86AudioRaiseVolume")}, tr("Volume up"), {}};
        case Quieter: return {{key("XF86AudioLowerVolume")}, tr("Volume down"), {}};
        case Mute: return {{key("XF86AudioMute")}, tr("Sound on or off"), {}};
        case Play: return {{key("XF86AudioPlay")}, tr("Play"), {}};
        case Pause: return {{key("XF86AudioPause")}, tr("Pause"), {}};
        case NextTrack: return {{key("XF86AudioNext")}, tr("Next song"), {}};
        case PreviousTrack: return {{key("XF86AudioPrev")}, tr("Previous song"), {}};
        case Brighter: return {{key("XF86MonBrightnessUp")}, tr("Brighter"), {}};
        case Dimmer: return {{key("XF86MonBrightnessDown")}, tr("Dimmer"), {}};
        case Screenshot: return {{}, tr("Screenshot"), "screenshot"};
        case Lock: return {{}, tr("Locking the screen"), "lock"};
        case ScrollDown: return scroll(5, tr("Scrolling down"));
        case ScrollUp: return scroll(-5, tr("Scrolling up"));
        case ScrollDownFar: return scroll(15, tr("Scrolling down"));
        case ScrollUpFar: return scroll(-15, tr("Scrolling up"));
        case ToTop: return edit("ctrl+Home", "", tr("To the top"));
        case ToBottom: return edit("ctrl+End", "", tr("To the bottom"));
        case Copy: return edit("ctrl+c", "ctrl+shift+c", tr("Copy"));
        case Paste: return edit("ctrl+v", "ctrl+shift+v", tr("Paste"));
        case Cut: return edit("ctrl+x", "", tr("Cut"));
        case Undo: return edit("ctrl+z", "", tr("Undo"));
        case Redo: return edit("ctrl+shift+z", "", tr("Redo"));
        case Save: return edit("ctrl+s", "", tr("Save"));
        case SelectAll: return edit("ctrl+a", "", tr("Select all"));
        }
    }

    const auto shortcut = [&](const QString &what) {
        const Binds::Bind *bind = binds ? binds->find(what) : nullptr;
        if (!bind)
            return Command{};
        Action press;
        press.type = Action::Shortcut;
        press.text = bind->does;
        press.keys = bind->keys;
        press.amount = 1;
        return Command{{press}, bind->does, {}};
    };
    if (const Command command = shortcut(said); command.isValid())
        return command;
    const auto [name, goes] = askedFor(said);
    if (name.isEmpty())
        return {};
    // What the user has made clear before comes first, unless that app is gone.
    QString known = learned ? learned->find(name) : QString();
    if (known.startsWith('/') && !QFileInfo(known).isDir())
        known.clear();
    App app = known.endsWith(".desktop") ? apps.find(known) : App();
    if (known.isEmpty() || (known.endsWith(".desktop") && !app.isValid())) {
        known.clear();
        app = apps.find(name);
    }
    if (goes) {
        const Window there = app.isValid() ? windowOf(app, windows) : windowNamed(name, windows);
        if (there.isValid())
            return {{wentTo(there.address)}, tr("Going to %1").arg(app.isValid() ? app.name : there.appClass.section('.', -1)), {}, name};
    }
    if (app.isValid())
        return {{opened(app.id)}, tr("Opening %1").arg(app.name), {}, name};
    if (known.startsWith('/'))
        return {{opened(known)}, tr("Opening %1").arg(known.section('/', -1, -1, QString::SectionSkipEmpty)), {}, name};
    const QUrl address = Apps::address(known.isEmpty() ? name : known);
    // "Open the theme menu", and "open the browser" when no app is called that.
    static const QRegularExpression article("^(?:the|my|de|het|mijn) ", QRegularExpression::CaseInsensitiveOption);
    if (address.isEmpty())
        return known.isEmpty() ? shortcut(QString(name).remove(article)) : Command{};
    const QString place = address.host().isEmpty() ? address.path() : address.host();
    return {{opened(address.toString(QUrl::FullyEncoded))}, tr("Opening %1").arg(place), {}, name};
}

Instant::Word Instant::word(const QString &said) {
    static const QHash<QString, Word> all = [] {
        QHash<QString, Word> all;
        const auto add = [&all](Word word, const char *phrases) {
            for (const QString &phrase : QString::fromUtf8(phrases).split('|'))
                all.insert(phrase, word);
        };
        add(Word::Filler, "ok|oke|oké|okay|okee|oh|ah|aha|uh|uhm|um|eh|ehm|hm|hmm|mm|mhm|so|well|right|alright|good|great|nice|cool|super|perfect|thanks|thank you|thank you "
                    "very much|thanks a lot|cheers|hello|hi|hey|dus|nou|tja|zo|top|prima|goed|mooi|fijn|precies|bedankt|dank je|dank u|dankjewel|dank je wel|dank u "
                    "wel|hallo|hoi|gut|danke|danke schön|toll|merci|super merci|bien|gracias|vale|bueno|omargo|hey omargo|hallo omargo");
        add(Word::Yes, "yes|yeah|yep|yup|sure|yes please|yes do it|do it|go ahead|yes go ahead|ja|jawel|ja hoor|ja graag|ja doe maar|doe maar|ja doe dat|doe dat maar|zeker|ja "
                 "is goed|is goed|prima doe maar|ja bitte|mach das|ja mach das|oui|oui vas y|sí|si|sí hazlo");
        add(Word::No, "no|nope|no thanks|no thank you|don't|don't do it|do not|no don't|better not|nee|nee dank je|nee bedankt|niet doen|nee niet doen|doe maar niet|nee doe maar "
                "niet|liever niet|laat maar|nein|nein danke|lass das|non|non merci|no gracias");
        add(Word::Stop, "stop|stop it|stop that|stop now|cancel|cancel that|cancel it|abort|never mind|nevermind|forget it|stoppen|stop maar|stop ermee|stop daarmee|stop met dat|hou "
                  "op|houd op|hou maar op|ophouden|annuleer|annuleren|annuleer dat|halt|stopp|hör auf|abbrechen|arrête|arrête toi|para|detente|basta");
        add(Word::Deaf, "stop listening|don't listen|do not listen|quit listening|stop listening to me|microphone off|turn off the microphone|turn the microphone off|mute yourself|go to "
                  "sleep|stop met luisteren|stop maar met luisteren|niet meer luisteren|luister niet meer|luister niet|microfoon uit|zet de microfoon uit|zet je microfoon "
                  "uit|doe de microfoon uit|ga maar slapen|ga slapen|hör auf zuzuhören|mikrofon aus|arrête d'écouter|deja de escuchar");
        add(Word::Wait, "wait|wait a moment|wait a minute|wait a second|hold on|hang on|one moment|just a moment|pause|wacht|wacht even|wacht eens|wacht eens even|even wachten|momentje|een "
                  "momentje|ogenblikje|pauze|pauzeer|warte|warte mal|moment|einen moment|attends|un moment|espera|un momento");
        add(Word::GoOn, "continue|go on|carry on|keep going|resume|proceed|ga door|ga maar door|ga verder|ga maar verder|verder|doorgaan|weiter|mach weiter|continúa|sigue");
        return all;
    }();
    static const QRegularExpression around("[^\\p{L}\\p{N}']+", QRegularExpression::UseUnicodePropertiesOption),
        please("^((ok|oke|oké|okay|nou|hey|hé|omargo) )+(?=\\S)|( (please|now|then|maar|even|graag|alsjeblieft|alstublieft|bitte|omargo|dan|nu))+$");
    QString plain = said.toLower().replace(QChar(0x2019), '\'').replace(around, " ").trimmed();
    if (const auto found = all.constFind(plain); found != all.constEnd())
        return *found;
    return all.value(plain.remove(please).trimmed(), Word::None);
}

bool Instant::isAddressed(const QString &said) {
    // And what a small speech model makes of the name.
    static const QRegularExpression name("^\\W*((hey|hé|hi|hallo|hello|ok|oké|okay|ja|yes|nou)\\W+)?(omargo|omar ?go|o,? ?margo|amargo|omarga|omargot)\\b",
                                         QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    return name.match(said).hasMatch();
}

bool Instant::beginsWithNo(const QString &said) {
    static const QRegularExpression no("^\\W*(no|nope|don't|do not|nee|niet|nein|non|stop|wait|wacht|warte)\\b",
                                       QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    return no.match(QString(said).replace(QChar(0x2019), '\'')).hasMatch();
}

bool Instant::isUnfinished(const QString &said) {
    static const QRegularExpression more("(,|-|…|\\.\\.\\.|\\b(and|or|but|the|a|an|to|in|on|at|of|for|with|from|then|that|because|if|when|my|en|of|maar|de|het|een|naar|op|aan|van|voor"
                                         "|met|uit|dan|dat|die|omdat|als|mijn|und|oder|aber|der|die|das|ein|eine|zu|im|auf|mit|von|für|et|ou|mais|le|la|les|un|une|à|dans|sur|avec|pour"
                                         "|y|o|pero|el|los|las|una|en|con|para))\\W?$",
                                         QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    static const QRegularExpression whole("[.!?]$");
    const QString text = said.trimmed();
    // Whisper puts a full stop behind everything, also behind "open the."
    return more.match(text).hasMatch() && !(whole.match(text).hasMatch() && text.count(' ') > 6);
}
