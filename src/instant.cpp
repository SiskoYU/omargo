#include "instant.h"

#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

#include "debuglog.h"
#include "gate.h"
#include "input.h"
#include "labels.h"
#include "ownsettings.h"

namespace {

enum Wish {
    Stop, Hide, OpenSettings, Clear, BarAway, BarBack,
    CloseIt, FullScreen, LeaveFullScreen, NextWorkspace, PreviousWorkspace,
    Louder, Quieter, Mute, Play, Pause, NextTrack, PreviousTrack, Brighter, Dimmer, Screenshot, Lock, RecordIt, RecordNoMore,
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
    // The command bar, for now. For good it is a setting: see switches.
    {BarAway, "hide bar|hide command bar|bar away|away bar|command bar away|away command bar|close command bar|verberg balk|verberg commandobalk|balk verbergen|commandobalk "
              "verbergen|balk weg|commandobalk weg|haal balk weg|haal commandobalk weg|balk wegdoen|sluit commandobalk"},
    {BarBack, "show bar|show command bar|show bar again|show command bar again|bring back bar|bring back command bar|bring bar back|bring command bar "
              "back|bar back|back bar|command bar back|back command bar|laat balk zien|laat commandobalk zien|laat balk weer zien|laat commandobalk weer zien|toon balk|toon "
              "commandobalk|toon balk weer|balk terug|commandobalk terug|haal balk terug|haal commandobalk terug"},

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
    // Always with the screen in it: "stop recording" can be about an app that records.
    {RecordIt, "record screen|start screen recording|start recording screen|start recording of screen|begin screen recording|begin recording screen|screen recording on|start "
               "schermopname|begin schermopname|begin met schermopname|start met schermopname|schermopname starten|schermopname beginnen|neem scherm op|scherm opnemen|start opname van "
               "scherm|begin opname van scherm|begin met scherm opnemen|begin met opnemen van scherm|start opnemen van scherm|start scherm opname"},
    {RecordNoMore, "stop screen recording|stop recording screen|stop recording of screen|end screen recording|finish screen recording|screen recording off|stop "
                   "schermopname|stop met schermopname|schermopname stoppen|beëindig schermopname|stop opname van scherm|stop met scherm opnemen|stop met opnemen van "
                   "scherm|stop opnemen van scherm|stop scherm opname"},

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
    {Undo, "undo|undo that|undo it|ongedaan|maak ongedaan|dat ongedaan|ongedaan maken"},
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

// What of Omargo's own can be turned on and off, by the names OwnSettings has for
// it and what people call it.
struct Switch {
    const char *setting;
    const char *called;
    const char *on, *off; // What says it without that name.
    const char *isOn = "on", *isOff = "off"; // What OwnSettings calls the two.
};

const Switch switches[] = {
    {"answer_aloud", "voice mode|voicemode|voice modus|spraakmodus|voice|stem|talking back|answering aloud|terugpraten|hardop antwoorden",
     "start voice mode|talk back|talk back to me|start talking back|start talking back to me|answer aloud|answer out loud|praat|praat terug|praat tegen me|begin terug te praten|antwoord hardop|je mag "
     "terugpraten",
     "stop voice mode|stop talking back|stop talking back to me|don't talk back|do not talk back|don't talk back to me|no more talking back|stop answering aloud|stop answering out loud|don't answer "
     "aloud|don't answer out loud|praat niet|praat niet terug|praat niet tegen me|niet terugpraten|stop met terugpraten|antwoord niet hardop|niet hardop antwoorden|je hoeft niet terug te praten"},
    {"fast_mode", "fast mode|fastmode|snelle modus|snelle stand", "use fast mode|switch to fast mode|go to fast mode|gebruik fast mode|gebruik snelle modus|schakel over naar fast mode|ga naar fast mode",
     "stop fast mode|stop using fast mode|leave fast mode|gebruik geen fast mode"},
    {"presentation", "command bar|commandbar|commandobalk", "use command bar|command bar back on|gebruik commandobalk", "stop using command bar|gebruik geen commandobalk"},
    // Not "debugging", which is also what somebody does in the app in front of them.
    {"debug_log", "debug log|debuglog|debug logging|debug logboek", "", ""},
    // To stop listening for now is a word of its own: Word::Deaf.
    {"listening", "always listening|permanent listening|constant listening|continuous listening|altijd luisteren|permanent luisteren|continu luisteren|constant luisteren",
     "always listening|do permanent listening|do always listening|always listen|always listen to me|keep listening|keep listening to me|listen all time|listen permanently|listen continuously|"
     "listen constantly|altijd luisteren|luister altijd|luister altijd naar me|blijf luisteren|blijf naar me luisteren|luister permanent|luister continu|luister constant|permanent luisteren",
     "only listen while i hold key|only listen while i hold shortcut|luister alleen als ik toets vasthoud|luister alleen als ik toetsen vasthoud", "always", "held"},
};

const QHash<QString, Instant::Command> &ownSwitches() {
    static const QHash<QString, Instant::Command> all = [] {
        QHash<QString, Instant::Command> found;
        // Neither on nor off.
        for (const char *said : {"use small panel", "use only small panel", "switch to small panel", "go back to small panel", "gebruik kleine paneel", "gebruik klein paneel",
                                 "gebruik alleen kleine paneel", "schakel over naar kleine paneel", "ga terug naar kleine paneel"})
            found.insert(said, {{}, {}, "setting", {}, false, "presentation", "compact"});
        for (const Switch &one : switches) {
            const auto add = [&](const QString &said, const char *value) {
                if (!said.isEmpty())
                    found.insert(said, {{}, {}, "setting", {}, false, one.setting, value});
            };
            QStringList names = QString::fromUtf8(one.called).split('|');
            for (const QString &name : QStringList(names))
                names << "your " + name << "je " + name << "jouw " + name;
            for (const QString &name : std::as_const(names)) {
                for (const char *way : {"%1 on", "on %1", "%1 aan", "enable %1", "activate %1", "switch %1 on", "switch on %1", "schakel %1 in", "%1 inschakelen", "%1 aanzetten", "activeer %1"})
                    add(QString::fromUtf8(way).arg(name), one.isOn);
                for (const char *way : {"%1 off", "off %1", "%1 uit", "disable %1", "deactivate %1", "switch %1 off", "switch off %1", "schakel %1 uit", "%1 uitschakelen", "%1 uitzetten", "deactiveer %1"})
                    add(QString::fromUtf8(way).arg(name), one.isOff);
            }
            for (const QString &said : QString::fromUtf8(one.on).split('|'))
                add(said, one.isOn);
            for (const QString &said : QString::fromUtf8(one.off).split('|'))
                add(said, one.isOff);
        }
        return found;
    }();
    return all;
}

// "Praat maar weer terug" and "don't talk back any more", without what makes no
// difference. That it is one more time does: a bare "praat" is no request.
QString withoutAgain(const QString &plain) {
    static const QRegularExpression again("(^| )(again|weer|maar|meer|any ?more)(?= |$)");
    const QString rest = QString(plain).replace(QChar(0x2019), '\'').remove(again).trimmed();
    return rest == "praat" && rest == plain ? QString() : rest;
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

// What is said without its capitals and signs.
QString wordsOf(const QString &said) {
    static const QRegularExpression around("[^\\p{L}\\p{N}']+", QRegularExpression::UseUnicodePropertiesOption);
    return said.toLower().replace(QChar(0x2019), '\'').replace(around, " ").trimmed();
}

// Its name in front, and what a small speech model makes of that.
const QRegularExpression &calling() {
    static const QRegularExpression name("^\\W*((hey|hé|hi|hallo|hello|ok|oké|okay|ja|yes|nou)\\W+)?(omargo|omar ?go|o,? ?margo|amargo|omarga|omargot)\\b",
                                         QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    return name;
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

// An app or a window goes by this name, or the user has made it mean something.
bool isTaken(const QString &name, Apps &apps, const QList<Window> &windows, const Learned *learned) {
    if ((learned && !learned->find(name).isEmpty()) || apps.find(name).isValid())
        return true;
    // Of a page or a file in it too: "(2) Astra - Chromium", "● astra.txt - Notes".
    static const QRegularExpression between("\\s+[-–—|·]\\s+", QRegularExpression::UseUnicodePropertiesOption),
        around("^(?:\\(\\d+\\)|\\W)+|\\.\\w{1,5}$", QRegularExpression::UseUnicodePropertiesOption);
    return std::any_of(windows.begin(), windows.end(), [&](const Window &window) {
        const QStringList titles = window.title.simplified().split(between);
        return isSame(window.appClass, name) || isSame(window.appClass.section('.', -1), name)
            || std::any_of(titles.begin(), titles.end(), [&](const QString &title) { return isSame(title, name) || isSame(QString(title).remove(around), name); });
    });
}

// "Switch to Sol", "gebruik het Terra-model": the model of the AI in use that is
// meant, when there is no doubt about it. It says "model", or nothing else on this
// PC is called that.
QString modelIn(const QString &said, Apps &apps, const QList<Window> &windows, const Learned *learned, const QVariantList &models) {
    static const QRegularExpression form("^(?:(?:switch|change)(?: over| back)* to|go back to|use|start using|(?:switch|change|set) (?:the |your )?model to"
                                         "|(?:schakel|wissel)(?: weer)?(?: over| terug)?(?: weer)? naar|ga(?: weer)? terug naar|stap(?: weer)? over (?:op|naar)|gebruik(?: weer)?"
                                         "|(?:verander|wissel|zet|wijzig) (?:het |je )?model (?:naar|in|op)) (.+?)(?: again| instead| from now on| weer| vanaf nu)?$",
                                         QRegularExpression::CaseInsensitiveOption),
        article("^(?:the|your|de|het|je) ", QRegularExpression::CaseInsensitiveOption), kind("(?:^|[ -])model\\b", QRegularExpression::CaseInsensitiveOption),
        // In the name of some model as well, but "switch to preview" is about a tab.
        ordinary("^(?:auto|preview|chat|search|code|coder|research|live|image|vision|audio|video|text|fast|free|latest)$", QRegularExpression::CaseInsensitiveOption);
    const QString name = form.match(said).captured(1).remove(article);
    if (name.isEmpty() || (!kind.match(said).hasMatch() && (ordinary.match(name).hasMatch() || isTaken(name, apps, windows, learned))))
        return {};
    const QVariantList meant = OwnSettings::modelsCalled(name, models);
    return meant.size() == 1 ? meant.first().toMap().value("id").toString() : QString();
}

// "Log that", "zet dat in het log": a mark where something went wrong. Also right
// behind saying so: "That's not right. Can you log that?"
bool isForTheLog(const QString &request) {
    static const QRegularExpression form("^(?:log (?:that|this|it|dat|dit|het)"
                                         "|(?:(?:log|note|write|put|mark|zet|schrijf|noteer) (?:that|this|it|dat|dit|het)(?: (?:down|op|even|maar))*|make a note(?: of (?:that|this|it))?|put a mark"
                                         "|zet een (?:markering|merkteken)) in(?:to)? (?:the |your |de |het |je )?(?:debug ?)?log(?:boek)?)$",
                                         QRegularExpression::CaseInsensitiveOption),
        after("^(.+)(?:[.,;:!?…]+|\\s(?:and|so|en|dus))\\s+(.+)$");
    const auto two = after.match(request.simplified());
    return form.match(plainRequest(request)).hasMatch() || (form.match(plainRequest(two.captured(2))).hasMatch() && !DebugLog::complaint(two.captured(1)).isEmpty());
}

// What people say around a request when they talk, and what a small speech model makes of
// "workspace 5": "Nice, thanks. Let's go to Workspace5". Only for what windows,
// apps and workspaces are asked to do: "nice, copy that" asks for nothing.
QString withoutStart(const QString &request) {
    static const QRegularExpression before(
        "^(?:(?:hey|hi|hello|ok|okay|oké|oke|k|alright|all right|right|well|so|and|then|now|also|just|please|yes|yeah|great|good|very good|very nice|nice|cool|awesome|excellent|perfect|thanks(?: a lot)?"
        "|thank you(?: very much| so much)?|omargo|let's|let us|(?:can|could|shall) we|i want to|i'd like to|go ahead and|go (?:and|to)(?= (?:open|start|launch|close)\\b)"
        "|hoi|hé|hee|ja|nou|dus|en|dan|nu|ook|even|goed|heel goed|mooi|prima|top|bedankt|dank je(?: wel)?|laten we|(?:kunnen|zullen) we|ik wil(?: graag)?)(?![\\w'])[\\s,.!-]*)+",
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    // "Open, Excel there": a short breath before a name.
    static const QRegularExpression breath("\\b(open|start|launch), (?=\\w)", QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    const QString said = request.simplified().replace(QChar(0x2019), '\'').replace(breath, "\\1 ");
    const auto match = before.match(said);
    return match.hasMatch() && match.capturedLength() < said.size() ? said.mid(match.capturedLength()) : said;
}

QString loosely(const QString &request) {
    static const QRegularExpression::PatternOptions loose = QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption;
    static const QRegularExpression after("[\\s,]+(?:here|over here|in here|hier|too|as well|again|ook|weer)$", loose),
        kind("\\b(?:some (?:kind|sort) of|een of ander|een soort(?: van)?) ", loose),
        going("^(?:going to|go (?:back|over) to|back to|take me (?:back )?to|bring me (?:back )?to|ga (?:maar |weer |terug )+naar|terug naar) ", loose),
        closing("^close (?:off|out of) (?=\\S)", loose),
        // "Workspace1", "work place 2", "werkruimte2".
        glued("\\b(?:work[ -]?(?:space|place)s?|werk[ -]?(?:ruimte|plek|blad))(?: number| nummer)?[ -]?(\\d+)\\b", loose),
        // "WorkspaceOne". Spoken it is two words, and "workspace to" is seen to below.
        written("\\b(?:workspace|werkruimte)-?(one|two|three|four|five|six|seven|eight|nine|ten|een|twee|drie|vier|vijf|zes|zeven|acht|negen|tien)\\b", loose),
        place("\\bwork[ -]?place(?= )", loose),
        sounds("\\bworkspace (to|too|for|fore|won)$", loose);
    QString rest = request;
    if (rest.size() > 160)
        return {};
    // Twice, for "Okay, great. Can you also close the browser?" has them on both sides.
    for (int i = 0; i < 2; ++i)
        rest = plainRequest(withoutStart(rest));
    rest.remove(kind).replace(going, "go to ").replace(closing, "close ").replace(glued, "workspace \\1").replace(written, "workspace \\1").replace(place, "workspace");
    if (const auto match = sounds.match(rest); match.hasMatch()) {
        const QString heard = match.captured(1).toLower();
        rest = rest.left(match.capturedStart(1)) + (heard == "won" ? "1" : heard.startsWith('t') ? "2" : "4");
    }
    return rest.remove(after);
}

// The one window that goes by this name: "the browser", "Excel", "Pinta". With more of
// them it is the one they work in, and otherwise nobody knows.
Window windowCalled(const QString &name, Apps &apps, const QList<Window> &windows, const Learned *learned) {
    const QString known = learned ? learned->find(name) : QString();
    const App app = known.endsWith(".desktop") ? apps.find(known) : apps.find(name);
    // A website that is an app of its own runs in a browser, and its class says so.
    static const QSet<QString> browsers{"browser", "webbrowser", "internet", "web", "chrome", "chromium", "google", "brave", "edge", "microsoft", "vivaldi", "opera", "firefox", "helium", "default"},
        small{"the", "my", "this", "that", "de", "het", "mijn", "dit", "deze", "die", "window", "app", "venster"};
    QStringList words = Labels::words(name);
    words.removeIf([](const QString &word) { return small.contains(word); });
    const bool saysBrowser = std::all_of(words.begin(), words.end(), [](const QString &word) { return browsers.contains(word); });
    const auto isOfApp = [&app](const Window &window) { return app.isValid() && (isSame(window.appClass, app.windowClass) || isSame(window.appClass + ".desktop", app.id)); };
    const bool isThere = std::any_of(windows.begin(), windows.end(), isOfApp);
    QList<Window> found;
    for (const Window &window : windows) {
        // Not by what is open in it: "close the letter" may be about the paper on the desk.
        Window bare = window;
        bare.title.clear();
        bool named = false;
        const bool meant = Gate::isMeant(name, bare, &named) && named;
        if (isThere ? isOfApp(window) : meant && !(saysBrowser && window.appClass.contains("__")))
            found << window;
    }
    const Window front = current(windows);
    if (found.size() > 1 && front.isValid() && std::any_of(found.begin(), found.end(), [&front](const Window &window) { return window.isSame(front); }))
        return front;
    return found.size() == 1 ? found.first() : Window();
}

// "The browser" in "close the browser" and in "move the browser to workspace 2".
QString shownName(const Window &window, Apps &apps) {
    for (const App &app : apps.all())
        if (isSame(window.appClass, app.windowClass) || isSame(window.appClass + ".desktop", app.id))
            return app.name;
    return window.appClass.section('.', -1);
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

Instant::Command Instant::ahead(const QString &request, Apps &apps, const QList<Window> &windows, const Learned *learned, QString *rest) {
    if (rest)
        rest->clear();
    // A greeting isn't the first part of anything.
    const QString whole = withoutStart(request);
    QString left;
    const QList<Command> known = inTurn(whole, apps, windows, learned, &left);
    if (known.isEmpty() || left.isEmpty())
        return {};
    if (rest)
        *rest = left;
    Command command = together(known);
    if (command.actions.size() == 1 && command.actions[0].type == Action::Open)
        for (const App &app : apps.all())
            if (app.id == command.actions[0].text)
                // One more terminal is safe, and one that is there may be busy.
                if (const Window there = windowOf(app, windows); there.isValid() && !Gate::isTerminal(there))
                    command = {{wentTo(there.address)}, tr("Going to %1").arg(app.name), {}, command.name};
    return command;
}

// Whatever comes after something that is opened would be about where that was, and it may
// take seconds to come up. So nothing does, except for one more to open.
static bool mayFollow(const QList<Instant::Command> &all) {
    const auto opens = [](const Instant::Command &command) { return command.actions.last().type == Action::Open; };
    for (qsizetype i = 1; i < all.size(); ++i)
        if (opens(all[i - 1]) && !(opens(all[i]) && all[i].actions.size() == 1 && !Apps::isAddress(all[i].actions[0].text)))
            return false;
    return true;
}

// Between one thing and the next: "open the browser, and then", "go there. Now".
static const QRegularExpression &between() {
    static const QRegularExpression all("(?:\\s*[,;]|[.!?])\\s+(?:(?:and then|and|then|en dan|en daarna|en|dan|daarna)\\s+)?(?=\\S)|\\s+(?:and then|and|then|en dan|en daarna|en|dan|daarna)\\s+(?=\\S)",
                                        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    return all;
}

// After "and" comes something, even though nobody knows what.
static QString goingOn(const QString &soFar) {
    static const QRegularExpression more("(?:[,;]|[,;]?\\s*\\b(?:and then|and|then|en dan|en daarna|en|dan|daarna))[\\s.…]*$", QRegularExpression::CaseInsensitiveOption);
    const auto open = more.match(soFar);
    return withoutStart(open.hasMatch() ? soFar.left(open.capturedStart()).trimmed() + ", …" : soFar);
}

QString Instant::firstPart(const QString &said, QString *after) {
    const QString all = goingOn(said);
    const auto stop = between().match(all);
    if (after)
        *after = stop.hasMatch() ? all.mid(stop.capturedEnd()) : QString();
    return stop.hasMatch() ? all.left(stop.capturedStart()) : QString();
}

QString Instant::finished(const QString &soFar) {
    const QString all = goingOn(soFar);
    qsizetype end = 0;
    for (auto stops = between().globalMatch(all); stops.hasNext();)
        end = stops.next().capturedStart();
    return all.left(end).trimmed();
}

Instant::Command Instant::followedBy(const Command &first, const Command &next, Apps &apps, const QList<Window> &windows) {
    if (next.actions.size() != 1 || (next.actions[0].type != Action::Open && next.actions[0].type != Action::Focus))
        return {};
    // One more of what is open already may not be what they want.
    if (next.actions[0].type == Action::Open && windowOf(apps.find(next.actions[0].text), windows).isValid())
        return {};
    if (!first.isValid())
        return next;
    return mayFollow({first, next}) ? together({first, next}) : Command();
}

Instant::Command Instant::meanwhile(const QString &soFar, Apps &apps, const QList<Window> &windows, const Learned *learned, QString *rest) {
    // "Go to the workspace to the right" isn't about the second one.
    static const QRegularExpression goesOn("\\b(?:work[ -]?(?:space|place)|werk[ -]?(?:ruimte|plek|blad)) (?:to|too|for|fore|won)[\\s.,;…!?]*$", QRegularExpression::CaseInsensitiveOption);
    if (goesOn.match(soFar).hasMatch())
        return {};
    QString left;
    QList<Command> known = inTurn(goingOn(soFar), apps, windows, learned, &left);
    if (rest)
        *rest = left;
    if (known.isEmpty())
        return {};
    if (!left.isEmpty()) {
        // What comes next can change how this is done: a page opens in the browser by
        // itself, and what is open already is only gone to when nobody knows the rest.
        const auto opened = [&apps](const Command &command) {
            const Action &action = command.actions.last();
            return action.type == Action::Open ? apps.find(action.text) : App();
        };
        // With the next thing said to its end, it is no page.
        const App browser = apps.find("browser");
        if (browser.isValid() && opened(known.last()).id == browser.id && !between().match(left).hasMatch())
            known.removeLast();
        if (known.isEmpty() || (known.size() == 1 && known[0].actions.size() == 1 && opened(known[0]).isValid() && windowOf(opened(known[0]), windows).isValid()))
            return {};
        return together(known);
    }
    // All of it is known, but it may have ended in the middle of a name. A workspace has
    // none, and one too many there is nothing to regret.
    Command command = together(known);
    const auto isPlace = [](const Action &action) { return action.type == Action::Focus && action.window.startsWith("workspace:"); };
    while (!command.actions.isEmpty() && !isPlace(command.actions.last()))
        command.actions.removeLast();
    if (command.actions.isEmpty())
        return {};
    return {command.actions, tr("Workspace %1").arg(command.actions.last().window.section(':', 1)), {}};
}

// "Open up my scratchpad", "sluit de scratchpad". One key does both, so it is pressed only
// when that isn't how it is already.
static Instant::Command aboutPlace(QString said, const Binds *binds, const QList<Window> &windows) {
    static const QRegularExpression::PatternOptions loose = QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption;
    static const QRegularExpression opening("^(?:open(?: up)?|show(?: me)?|bring up|pull up|go to|switch to|toon|laat|ga naar) (.+?)(?: up| open| zien| openen)?$|^(.+) openen$", loose),
        closing("^(?:close|hide|dismiss|put away|leave|sluit|verberg) (.+?)(?: away)?$|^(.+) (?:sluiten|verbergen)$", loose), toggling("^(?:toggle )?(.+)$", loose),
        allowed("^(?:you (?:can|may)|je (?:mag|kunt|kan)) (?:now |nu )?", loose), article("^(?:the|my|that|this|your|de|het|mijn|die|dat|deze|dit|je) ", loose);
    if (!binds)
        return {};
    said.remove(allowed);
    const auto opens = opening.match(said), closes = closing.match(said);
    const auto match = opens.hasMatch() ? opens : closes.hasMatch() ? closes : toggling.match(said);
    const QString called = (match.captured(1) + match.captured(2)).remove(article);
    const Binds::Place place = binds->place(called);
    if (!place.key)
        return {};
    Action press;
    press.type = Action::Shortcut;
    press.text = place.key->does;
    press.keys = place.key->keys;
    press.amount = 1;
    // The last one they used in it.
    Window in;
    for (const Window &window : windows)
        if (place.isOpen && window.workspace == place.workspace && (!in.isValid() || window.focusOrder < in.focusOrder))
            in = window;
    if (opens.hasMatch() && place.isOpen)
        return in.isValid() ? Instant::Command{{wentTo(in.address)}, Instant::tr("Going to the %1").arg(called), {}} : Instant::Command{};
    if (closes.hasMatch() && !place.isOpen)
        return {};
    Instant::Command command{{press}, place.isOpen ? Instant::tr("Closing the %1").arg(called) : Instant::tr("Opening the %1").arg(called), {}};
    // Pressed on another monitor it comes there instead of going away.
    if (place.isOpen && !place.isHere) {
        if (!in.isValid())
            return {};
        command.actions.prepend(wentTo(in.address));
    }
    return command;
}

Instant::Command Instant::match(const QString &request, Apps &apps, const QList<Window> &windows, const Learned *learned, const Binds *binds, const QVariantList &models, bool hasBar) {
    if (isForTheLog(request))
        return {{}, {}, "setting", {}, false, "mark", request.simplified()};
    if (const Command place = aboutPlace(loosely(request), binds, windows); place.isValid())
        return place;
    const Command command = plainly(plainRequest(request), apps, windows, learned, binds, models, hasBar);
    if (command.isValid())
        return command;
    const QString said = loosely(request);
    if (said.isEmpty())
        return {};
    if (const Command one = aboutWindows(said, apps, windows, learned); one.isValid())
        return one;
    const QList<Command> all = inTurn(said, apps, windows, learned);
    return all.isEmpty() ? Command() : together(all);
}

Instant::Command Instant::together(QList<Command> all) {
    Command whole = all.takeFirst();
    for (const Command &one : std::as_const(all)) {
        whole.actions << one.actions;
        whole.say += ", " + one.say.left(1).toLower() + one.say.mid(1);
        if (whole.name.isEmpty())
            whole.name = one.name;
    }
    return whole;
}

// "OpenFirefox". Spoken it is two words, while "OpenShot" is an app by that name.
static QString apart(const QString &said, Apps &apps) {
    static const QRegularExpression glued("^([Oo]pen|[Ss]tart)(\\p{Lu}\\p{L}{2,}.*)$", QRegularExpression::UseUnicodePropertiesOption);
    const auto match = glued.match(said);
    return match.hasMatch() && !apps.find(said).isValid() ? match.captured(1) + ' ' + match.captured(2) : said;
}

// What is asked of windows, apps and workspaces, by someone who talks: loosely() has been
// over it. Named: which window it is about doesn't depend on which has the focus.
Instant::Command Instant::aboutWindows(const QString &heard, Apps &apps, const QList<Window> &windows, const Learned *learned, bool *named) {
    const QString said = apart(heard, apps);
    static const QRegularExpression::PatternOptions loose = QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption;
    if (named)
        *named = false;
    // "In workspace 2, open the drawing app".
    static const QRegularExpression in(QString("^(?:in|on|op) (?:the |de |het )?(?:workspace|werkruimte) (\\w+),? (.+)$"), loose);
    if (const auto match = in.match(said); match.hasMatch())
        if (const int number = workspaceNumber(match.captured(1))) {
            Command command = plainly(loosely(match.captured(2)), apps, windows, learned);
            if (command.actions.size() != 1 || command.actions[0].type != Action::Open)
                return {};
            command.actions.prepend(wentTo("workspace:" + QString::number(number)));
            if (named)
                *named = true;
            return command;
        }

    static const QRegularExpression moving(QString("^(?:move|send|put|bring|verplaats|zet|stuur|breng) (.+?) (?:over )?(?:to|on|onto|in|naar|op) ") + workspaceForm, loose);
    if (const auto match = moving.match(said); match.hasMatch() && workspaceForWindow(said) == 0) {
        const int number = workspaceNumber(match.captured(2));
        const Window window = number ? windowCalled(match.captured(1), apps, windows, learned) : Window();
        if (!window.isValid())
            return {};
        Action move = wentTo(window.address);
        move.type = Action::MoveWindow;
        move.text = QString::number(number);
        if (named)
            *named = true;
        return {{move}, tr("%1 to workspace %2").arg(shownName(window, apps)).arg(number), {}};
    }

    static const QRegularExpression closes("^(?:close|sluit) \\S|\\S (?:sluiten|dichtdoen)$", loose);
    if (closes.match(said).hasMatch()) {
        // "Take this away and close the app" is more than that.
        static const QRegularExpression more("[,;.!?]\\s|\\b(?:and|then|or|but|en|dan|daarna|of|maar)\\b", loose);
        if (more.match(said).hasMatch())
            return {};
        // Knows what is no window: a tab, all of them, the other one.
        const Closing wish = closing(said);
        // How they want it closed is a thing of its own.
        QString leaving;
        if (!wish.asked || !withoutLeaving(said, &leaving).isEmpty())
            return {};
        // "That thing in the browser" and "this email" are in a window. A "raam" is as
        // often one in the wall, so that is for the AI as well.
        static const QRegularExpression inside("\\b(?:in|on|of|from|at|inside|op|van|uit|bij|with|met|things?|ding(?:en)?|dingetje|one|screen|scherm|messages?|berichte?n?|e-?mails?|drawing|tekening|raam|ramen)\\b"
                                               "|\\b(?:this|that|these|those|dit|dat|deze|die) (?:\\w+ )*(?:mail|inbox)\\b", loose);
        if (inside.match(wish.called).hasMatch())
            return {};
        // "This" and "it" may be about something in the window, so those are for the AI.
        static const QRegularExpression whole("^(?:(?:this|that|the|current|active|whole|my|dit|deze|dat|de|het|huidige|hele|mijn) )*(?:window|app|application|program|venster|programma|applicatie)$", loose);
        const bool front = whole.match(wish.called).hasMatch();
        const Window window = front ? current(windows) : windowCalled(wish.called, apps, windows, learned);
        if (!window.isValid())
            return {};
        Action close = wentTo(window.address);
        close.type = Action::CloseWindow;
        if (named)
            *named = !front;
        return {{close}, front ? tr("Closing this window") : tr("Closing %1").arg(shownName(window, apps)), {}};
    }

    const Command command = plainly(said, apps, windows, learned);
    const auto isKnown = [](const Action &action) { return action.type == Action::Open || action.type == Action::Focus || action.type == Action::MoveWindow || action.type == Action::CloseWindow; };
    if (command.actions.isEmpty() || !std::all_of(command.actions.begin(), command.actions.end(), isKnown))
        return {};
    if (named)
        *named = std::none_of(command.actions.begin(), command.actions.end(), [](const Action &action) { return action.type == Action::MoveWindow || action.type == Action::CloseWindow; });
    return command;
}

// "Go to workspace 3 and open Excel there": what it begins with, for as long as that is
// known. Rest: what is left after that. Without it all has to be known, or nothing is.
QList<Instant::Command> Instant::inTurn(const QString &said, Apps &apps, const QList<Window> &windows, const Learned *learned, QString *rest) {
    static const QRegularExpression::PatternOptions loose = QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption;
    static const QRegularExpression there("\\s+(?:there|daar)$", loose);
    QList<Command> all;
    if (rest)
        rest->clear();
    for (qsizetype at = 0; at < said.size();) {
        // A comma also comes after "in workspace 2".
        Command one;
        qsizetype end = at, next = at;
        bool named = false;
        for (int longer = 0; longer < 2 && !one.isValid() && next < said.size(); ++longer) {
            const auto stop = between().match(said, next);
            end = stop.hasMatch() ? stop.capturedStart() : said.size();
            next = stop.hasMatch() ? stop.capturedEnd() : said.size();
            QString part = loosely(said.mid(at, end - at));
            // Where the one before it went.
            if (!all.isEmpty() && all.last().actions.last().type == Action::Focus)
                part.remove(there);
            one = aboutWindows(part, apps, windows, learned, &named);
        }
        // What "this window" is changes with the one before it.
        bool goes = one.isValid() && all.size() < 4 && (all.isEmpty() || named)
            // Ahead of the rest nothing goes that could be missed: what comes next may change it.
            && (!rest || std::all_of(one.actions.begin(), one.actions.end(), [](const Action &action) { return action.type == Action::Open || action.type == Action::Focus; }));
        // "Open the browser and go to example.com" is one page, in the browser that opens those.
        if (goes && !all.isEmpty() && one.actions.size() == 1 && one.actions[0].type == Action::Open && Apps::isAddress(one.actions[0].text)
            && all.last().actions.last().type == Action::Open)
            if (const App browser = apps.find("browser"); browser.isValid() && all.last().actions.last().text == browser.id)
                all.last().actions.removeLast();
        if (!all.isEmpty() && all.last().actions.isEmpty())
            all.removeLast();
        goes = goes && mayFollow(all + QList<Command>{one});
        if (!goes) {
            if (!rest)
                return {};
            // "In workspace 2, open a drawing app": there it is, whichever app that will be.
            static const QRegularExpression in("^(?:in|on|op) (?:the |de |het )?(?:work ?(?:space|place)|werk ?(?:ruimte|plek|blad)) ?(\\w+),? "
                                               "(?=(?:(?:can|could|would|will) you |(?:kun|kan|wil) je |please )*(?:open|start|launch)\\b)", loose);
            if (const auto match = in.match(said); at == 0 && match.hasMatch())
                if (const int number = workspaceNumber(match.captured(1))) {
                    *rest = said.mid(match.capturedEnd());
                    return {{{wentTo("workspace:" + QString::number(number))}, tr("Workspace %1").arg(number), {}}};
                }
            *rest = all.isEmpty() ? QString() : said.mid(at);
            return all;
        }
        all << one;
        at = next;
    }
    return all.size() < 2 && !rest && !all.isEmpty() && all[0].actions[0].type != Action::Open ? QList<Command>() : all;
}

Instant::Command Instant::plainly(const QString &said, Apps &apps, const QList<Window> &windows, const Learned *learned, const Binds *binds, const QVariantList &models, bool hasBar) {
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
        Command command = plainly(what, apps, windows, learned, binds);
        if (command.actions.size() != 1 || command.actions[0].type != Action::Open)
            return {};
        command.actions.prepend(wentTo("workspace:" + QString::number(number)));
        return command;
    }

    const QString plain = withoutFillers(said);
    // Only where there is something that records.
    const auto record = [binds](const QString &own) {
        const QList<Binds::Bind> all = binds ? binds->all() : QList<Binds::Bind>();
        const bool can = std::any_of(all.begin(), all.end(), [&own](const Binds::Bind &bind) { return bind.own == own; });
        return can ? Command{{}, own == "record stop" ? tr("Stopping the recording") : tr("Recording the screen"), "record", {}, false, {}, own} : Command{};
    };
    static const QRegularExpression heard("^(.+?) (?:with|met) ((?:(?:sound|audio|geluid|microphone|mic|microfoon|and|en) ?)+)$");
    if (const auto with = heard.match(plain); with.hasMatch() && wishes().value(with.captured(1), Stop) == RecordIt) {
        static const QRegularExpression sound("sound|audio|geluid"), microphone("mic");
        return record(QStringList{"record", sound.match(with.captured(2)).hasMatch() ? "sound" : "", microphone.match(with.captured(2)).hasMatch() ? "microphone" : ""}.join(' ').simplified());
    }
    static const QRegularExpression pointing("\\b(this|dit|deze)\\b", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression making("\\b(make|maak|maken)\\b", QRegularExpression::CaseInsensitiveOption);
    static const QSet<QString> bare{"hide", "verberg", "verbergen", "clear", "wis", "wissen", "leeg", "leegmaken", "lock", "vergrendel", "vergrendelen",
                                    "play", "resume", "speel af", "afspelen"};
    if ((bare.contains(plain) && pointing.match(said).hasMatch()) || (plain == "copy" && making.match(said).hasMatch()))
        return {};
    // "Show this bar" is about one in an app, and without a command bar they all are.
    const auto isForTheBar = [](Wish wish) { return wish == BarAway || wish == BarBack; };
    if (const auto found = wishes().constFind(plain); found != wishes().constEnd() && (!isForTheBar(*found) || (hasBar && !pointing.match(said).hasMatch()))) {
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
        case BarAway: return {{}, {}, "bar", {}, false, {}, "away"};
        case BarBack: return {{}, {}, "bar", {}, false, {}, "back"};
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
        case RecordIt: return record("record");
        case RecordNoMore: return record("record stop");
        case ScrollDown: return scroll(5, tr("Scrolling down"));
        case ScrollUp: return scroll(-5, tr("Scrolling up"));
        case ScrollDownFar: return scroll(15, tr("Scrolling down"));
        case ScrollUpFar: return scroll(-15, tr("Scrolling up"));
        case ToTop: return edit("ctrl+Home", "", tr("To the top"));
        case ToBottom: return edit("ctrl+End", "", tr("To the bottom"));
        case Copy: return edit("ctrl+c", "ctrl+shift+c", tr("Copy"));
        case Paste: return edit("ctrl+v", "ctrl+shift+v", tr("Paste"));
        case Cut: return edit("ctrl+x", "", tr("Cut"));
        case Undo: {
            static const QRegularExpression back("\\b(that|this|it|dat|dit|deze|het)\\b", QRegularExpression::CaseInsensitiveOption);
            Command undo = edit("ctrl+z", "", tr("Undo"));
            undo.pointsBack = back.match(said).hasMatch();
            return undo;
        }
        case Redo: return edit("ctrl+shift+z", "", tr("Redo"));
        case Save: return edit("ctrl+s", "", tr("Save"));
        case SelectAll: return edit("ctrl+a", "", tr("Select all"));
        }
    }

    if (const auto own = ownSwitches().constFind(withoutAgain(plain)); own != ownSwitches().constEnd())
        return *own;
    if (const QString model = modelIn(said, apps, windows, learned, models); !model.isEmpty())
        return {{}, {}, "setting", {}, false, "model", model};

    const auto shortcut = [&](const QString &what) {
        const Binds::Bind *bind = binds ? binds->find(what) : nullptr;
        if (!bind)
            return Command{};
        Action press;
        if (!bind->own.isEmpty())
            return record(bind->own);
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
                 "is goed|is goed|dat is goed|akkoord|prima doe maar|ja bitte|mach das|ja mach das|oui|oui vas y|sí|si|sí hazlo");
        add(Word::No, "no|nope|no thanks|no thank you|don't|don't do it|do not|no don't|better not|nee|nee dank je|nee bedankt|niet doen|nee niet doen|doe maar niet|nee doe maar "
                "niet|liever niet|laat maar|hoeft niet|dat hoeft niet|nee dat hoeft niet|drop it|just drop it|nein|nein danke|lass das|non|non merci|no gracias");
        add(Word::Stop, "stop|stop it|stop that|stop now|cancel|cancel that|cancel it|abort|never mind|nevermind|forget it|stoppen|stop maar|stop ermee|stop daarmee|stop met dat|hou "
                  "op|houd op|hou maar op|ophouden|annuleer|annuleren|annuleer dat|halt|stopp|hör auf|abbrechen|arrête|arrête toi|para|detente|basta");
        add(Word::Deaf, "stop listening|don't listen|do not listen|quit listening|stop listening to me|microphone off|turn off the microphone|turn the microphone off|mute yourself|go to "
                  "sleep|stop met luisteren|stop maar met luisteren|niet meer luisteren|luister niet meer|luister niet|microfoon uit|zet de microfoon uit|zet je microfoon "
                  "uit|doe de microfoon uit|stoppen met luisteren|ophouden met luisteren|hou op met luisteren|ga maar slapen|ga slapen|hör auf zuzuhören|mikrofon aus|arrête d'écouter|deja de escuchar");
        add(Word::Wait, "wait|wait a moment|wait a minute|wait a second|hold on|hang on|one moment|just a moment|pause|wacht|wacht even|wacht eens|wacht eens even|even wachten|momentje|een "
                  "momentje|ogenblikje|pauze|pauzeer|warte|warte mal|moment|einen moment|attends|un moment|espera|un momento");
        add(Word::Quiet, "quiet|be quiet|hush|shush|enough|that's enough|that is enough|stop talking|stop reading|stil|wees stil|wees eens stil|wees even stil|stil maar|still|be still|wees still|wees even still|hou je mond|hou even je mond|hou op met praten|stop met praten|stop met "
                   "voorlezen|genoeg|dat is "
                   "genoeg|zo is het genoeg|zwijg|sei still|ruhe|genug|silence|tais toi|assez|silencio|suficiente");
        add(Word::GoOn, "continue|go on|carry on|keep going|resume|proceed|ga door|ga maar door|ga verder|ga maar verder|verder|doorgaan|weiter|mach weiter|continúa|sigue");
        return all;
    }();
    static const QRegularExpression please("^((ok|oke|oké|okay|nou|hey|hé|omargo) )+(?=\\S)|( (please|now|then|maar|even|eens|nou|hoor|graag|alsjeblieft|alstublieft|bitte|omargo|dan|nu))+$"),
        repeated("^(.+?)( \\1)+$"), refused("^((no|nope|nee) )+(?=\\S)"), hesitant("(^| )(nou|hey|hé) (?!omargo)| (maar|even|eens|nou)( |$)");
    QString plain = wordsOf(said);
    if (const auto found = all.constFind(plain); found != all.constEnd())
        return *found;
    // "You can stop listening", "je mag nu stoppen met luisteren". A yes said like that
    // is something else.
    static const QRegularExpression may("^((ok|oke|oké|okay|nou|hey|hé|omargo|thanks|bedankt) )*(you (can|may|could)|(je|jij|u) (mag|kan|kunt)|(kun|kan|wil|wilt|kunt|mag) (je|jij|u)|(can|could|will|would) you) ((please|now|then|just|nu|even|eens|maar|dan|wel|weer) )*(?=\\S)");
    static const QRegularExpression thanks("( (thanks|thank you|bedankt|dank je|dank je wel|dank u))+$");
    if (may.match(plain).hasMatch())
        if (const Word word = all.value(QString(plain).remove(may).remove(thanks).remove(please), Word::None); word == Word::Deaf || word == Word::Stop || word == Word::Wait || word == Word::Quiet || word == Word::GoOn)
            return word;
    // "Ja maar" is the beginning of something else, and "nou ja" is a sigh.
    const bool unsure = hesitant.match(plain).hasMatch();
    plain = plain.remove(please).trimmed().replace(repeated, "\\1");
    if (const Word word = all.value(plain, Word::None); word != Word::None)
        return word == Word::Yes && unsure ? Word::None : word;
    // "Nee, stop" is a stop.
    const Word word = refused.match(plain).hasMatch() ? all.value(plain.remove(refused).replace(repeated, "\\1"), Word::None) : Word::None;
    return word == Word::Stop || word == Word::Wait || word == Word::No || word == Word::Deaf ? word : Word::None;
}

bool Instant::beginsWithYes(const QString &said) {
    static const QRegularExpression yes("^((ok|oke|oké|okay|nou|hey|hé|omargo|oh|well) )*(yes|yeah|yep|yup|sure|ja|jawel|jazeker|zeker|akkoord|go ahead|do it|doe maar)( |$)");
    return yes.match(wordsOf(said)).hasMatch();
}

namespace {
// What may be said for the thing a question asks about.
struct Deed {
    const char *asked;  // A word of it in the question.
    const char *always; // What names it by itself: "send", "verstuur maar".
    const char *withIt; // Also said about something else, so only with "it" behind it: "post it".
    const char *after;  // Only behind a yes: "yes, press Enter".
    const char *with;   // The little word that belongs to it at the end.
};
constexpr Deed deeds[] = {
    {"send", "send|verstuur|versturen|verzend|verzenden|sturen|stuur maar", "stuur", "", "off|op"},
    {"publish|post|share", "publish|publiceer|publiceren", "post|share|deel|plaats", "delen|plaatsen", ""},
    {"delete|trash|clear|throw", "delete|remove|verwijder|verwijderen|wissen|weggooien", "clear|trash|discard|wis", "", ""},
    {"uninstall", "uninstall|verwijder|verwijderen", "", "", ""},
    {"install", "install|installeer|installeren", "", "", ""},
    {"download", "downloaden", "download", "", ""},
    {"run|start|command|terminal", "run|execute|uitvoeren", "start", "starten", ""},
    {"close", "close|sluit|sluiten", "", "", "af"},
    {"change", "wijzig|wijzigen|verander|veranderen|aanpassen", "", "change", ""},
    {"open", "open|openen", "", "", ""},
    {"agree|accept", "accept|agree|accepteer|accepteren", "", "", ""},
    {"choose", "", "", "choose|pick|kies", ""},
    {"click", "", "", "click|klik", "on|op|aan"},
    {"press", "", "", "press( enter)?|druk(( maar)? op enter)?", "in"},
    {"type", "typen", "", "type|typ", "in"},
    {"write", "", "", "write|schrijf|schrijven", ""},
    {"save", "save|bewaar|bewaren|opslaan", "", "", ""},
    {"paste", "paste|plak|plakken", "", "", ""},
    {"drop", "", "", "drop", ""},
    {"move", "", "move|verplaats", "verplaatsen", ""},
    {"add", "toevoegen", "", "add", ""},
    {"restart|turn off", "", "", "restart|shut down|herstart|herstarten|afsluiten|uitzetten", ""},
    {"sign in|log in", "sign( me)? in|log( me)? in|login|inloggen|aanmelden", "", "", ""},
    {"sign out|log out", "sign( me)? out|log( me)? out|logout|uitloggen|afmelden", "", "", ""},
};
// The ones that come in two halves, with what it is about in between.
constexpr struct {
    const char *asked, *first, *last;
} halves[] = {
    {"delete|trash|clear|throw", "gooi", "weg"}, {"delete|trash|clear|throw", "throw", "away"}, {"run|start|command|terminal", "voer", "uit"}, {"change", "pas", "aan"},
    {"save", "sla", "op"},                       {"restart|turn off", "zet", "uit"},            {"restart|turn off", "turn", "off"},             {"restart|turn off", "sluit", "af"},
    {"sign in|log in", "log", "in"},             {"sign in|log in", "meld", "aan"},             {"sign out|log out", "log", "uit"},              {"sign out|log out", "meld", "af"},
    {"add", "voeg", "toe"},
};
}

// What is left of "yes, just press the Save button please" in turn when the words around it
// are gone. "And then send it" says what has to come after something that is still to be done,
// and "yes but" is the beginning of something else: nothing is left of those.
static QStringList withoutManners(const QString &plain) {
    static const QString first("(ok|oke|oké|okay|prima|fine|uh|uhm|um|eh|ehm|omargo|hey|hé|yes|yeah|yep|sure|ja|jawel|zeker)");
    static const QRegularExpression notYet("^(" + first + " )*(and|then|en|dan|maar|but|after|daarna|eerst|first)\\b"),
        polite("^((" + first + "|please|just|now|nu|even|gewoon|graag|you can|you may|je mag( (het|hem|ze|dat|dit|die|deze))?|go ahead and) )+"),
        pressing("^((click|press|tap|hit|push|klik|druk|tik|on|op|the button|de knop|maar|even) )+"),
        after("( (please|now|nu|maar|even|graag|hoor|gerust|thanks|thank you|bedankt|dankjewel|alsjeblieft|alstublieft|omargo))+$"), button("( (button|knop))$");
    if (notYet.match(plain).hasMatch())
        return {};
    const QString asked = QString(plain).remove(polite), meant = QString(asked).remove(pressing);
    QStringList all;
    for (const QString &way : {meant, asked, plain})
        all << way << QString(way).remove(after) << QString(way).remove(after).remove(button);
    return all;
}

bool Instant::agrees(const QString &said, const QString &question, const QStringList &buttons) {
    // A question mark makes it a question, and "yes, but" isn't a yes, nor is one
    // that breaks off after that word.
    static const QRegularExpression doubtful("\\?|[,;:.…-]\\s*(maar|but)\\b|\\b(maar|but)\\s*(…|\\.\\.|[,-]\\s*$)", QRegularExpression::CaseInsensitiveOption);
    if (doubtful.match(said).hasMatch())
        return false;
    // Neither is a no, a "stop", or the "okay" that people say to each other, also when a
    // button is called that.
    if (const Word all = word(said); all != Word::None)
        return all == Word::Yes || all == Word::GoOn;
    static const QString it("it|that|this|them|these|him|het|dat|dit|hem|'m|ze|die|deze|everything|all|alles|allemaal"), which("(the|this|that|my|your|de|het|dit|dat|deze|die|mijn|je) "),
        little("(maar|even|nu|now|gewoon|gerust|please|just|er|hoor|graag)");
    QStringList behindYes, alone;
    // Of these the ones count that the question is about: "yes, delete it" is no
    // answer to whether a mail may go.
    const auto asks = [&question](const char *words) {
        return QRegularExpression(QString("\\b(%1)\\b").arg(words), QRegularExpression::CaseInsensitiveOption).match(question).hasMatch();
    };
    // By its name as well: behind a yes any of these, and alone only what the question
    // speaks of, for "delete the folder" may be about another thing than what was asked.
    QStringList things, meantThings;
    for (const char *thing : {"e ?mail|mail|mailtje|message|bericht|berichtje|reply|antwoord", "file|files|bestand|bestanden", "folder|map", "window|windows|venster|vensters", "command|commando", "post",
                              "setting|instelling", "text|tekst", "link", "address|adres", "program|programma|app", "changes|wijzigingen"}) {
        things << thing;
        if (asks(thing) || (things.size() == 1 && asks("send")))
            meantThings << thing;
    }
    const QString anyOfIt = QString("(%1|%2(%3))").arg(it, which, things.join('|')), justIt = meantThings.isEmpty() ? '(' + it + ')' : QString("(%1|%2(%3))").arg(it, which, meantThings.join('|'));
    const auto between = [](const QString &it) { return QString("( (%1|%2))*").arg(it, little); };
    for (const Deed &deed : deeds) {
        if (!asks(deed.asked))
            continue;
        const QString end = *deed.with ? QString("( (%1))?( %2)*").arg(deed.with, little) : QString();
        for (const char *words : {deed.always, deed.withIt, deed.after})
            if (*words)
                behindYes << '(' + QString(words) + ')' + between(anyOfIt) + end;
        if (*deed.always)
            alone << '(' + QString(deed.always) + ')' + between(justIt) + end;
        if (*deed.withIt)
            alone << '(' + QString(deed.withIt) + ')' + QString("( %1)*( %2)( %1)*").arg(little, justIt) + end;
    }
    for (const auto &deed : halves)
        if (asks(deed.asked)) {
            const auto both = [&deed](const QString &it) { return QString(deed.first) + QString("( (me|mij|ons|%1|%2))*").arg(it, little) + ' ' + deed.last + "( " + little + ")*"; };
            behindYes << both(anyOfIt);
            alone << both(justIt);
        }
    const QString doing = behindYes.isEmpty() ? QString() : "|((and|en) )?(" + behindYes.join('|') + ')';
    static const QString agreed("yes|yeah|yep|yup|sure|ja|jep|jawel|jazeker|zeker( weten)?|natuurlijk|tuurlijk|uiteraard|of course|absolutely|definitely|akkoord|ik ga akkoord|i agree|dat mag( wel)?|(i )?confirm( it)?|(ik )?bevestig( het)?|go for it"
                                "|(dat )?is (goed|prima)|that('s| is) fine|go ahead|just do it|do it|doe (het|dat) maar|doe maar|ga je gang");
    const QRegularExpression yes("^((ok|oke|oké|okay|prima|fine|uh|uhm|um|eh|ehm|((hey|hé) )?omargo) )*(" + agreed + ")( (" + agreed + "|please|now|then|ok|oke|oké|okay|fine|thanks|thank you|bedankt"
                                 "|dank (je|u)( wel)?|dankjewel|hoor|graag|prima|goed|gerust|nu|dan|alsjeblieft|alstublieft|omargo|i'm sure|ik weet het zeker|for sure|mag( wel)?|klopt|that('s| is) (ok|okay)|go (ahead|on)"
                                 "|do( it| that| this)?|doe( dat| het| dit| maar)*|ga( je gang|( maar)? (door|verder)| maar)" + doing + "))*$");
    const QString plain = wordsOf(said);
    if (yes.match(plain).hasMatch())
        return true;
    // Without a yes in front of it. What is left when the words around it are gone has to be
    // all of that: "delete the other one" and "don't log in" are something else.
    const QStringList ways = withoutManners(plain);
    const QRegularExpression deed("^(" + alone.join('|') + ")$");
    return (!alone.isEmpty() && (deed.match(ways.value(0)).hasMatch() || deed.match(ways.value(1)).hasMatch()))
        || std::any_of(buttons.begin(), buttons.end(), [&said](const QString &name) { return saysButton(said, name); });
}

bool Instant::saysButton(const QString &said, const QString &name) {
    // The whole name of the button, also without the "now" in front of it: half of
    // "Check in" or "Not now" is something else.
    static const QRegularExpression now("^(nu|now) "), button("^((the|de|het) (?=.* (button|knop)$))?(.+?)( (button|knop))?$");
    const QString called = wordsOf(name), plain = wordsOf(said);
    if (called.isEmpty() || said.contains('?'))
        return false;
    for (const QString &way : QStringList{plain} + withoutManners(plain))
        for (const QString &told : {way, button.match(way).captured(4)})
            if (told == called || told == QString(called).remove(now))
                return true;
    return false;
}

Instant::Saving Instant::saving(const QString &said) {
    static const QString it("it|that|this|them|these|the (file|document|drawing|sheet|picture|image|text|work|draft)|(all )?((the|my|your|these|any) )?changes|anything|everything|draft|het|dat|dit|hem|'m|ze|die|deze|alles"
                            "|(het|dit|dat) (bestand|document|concept)|(de|die|deze) (tekening|tekst|afbeelding)|(alle )?((de|mijn|deze) )?(wijzigingen|veranderingen)|concept"),
        little("maar|even|nu|now|gewoon|gerust|please|just|er|hoor|graag|dan|toch|ook|then|this time|deze keer|thanks|thank you|bedankt|dank je|dankjewel|alsjeblieft|alstublieft|omargo"),
        any = QString("( (%1|%2))*").arg(it, little), nothing("(niet|niets|niks)"),
        // "No, don't save" and "yes, don't save" are the same answer.
        first("^((no|nope|nee|yes|yeah|yep|sure|ja|jawel|ok|oke|oké|okay|prima|fine|well|nou|oh|uh|uhm|um|eh|hey|hé|omargo|please|just|gewoon|maar|and|en|then|dan|you can|you may|i want to|je mag|je kunt|je kan|dat mag je|" + it + ") )*"),
        close("(close|quit|exit|leave|go on|continue|sluit|sluiten|afsluiten|ga door|ga verder|doorgaan)"),
        saves = QStringList{
        "save (as|all)", "opslaan als", "alles opslaan", "(save|keep)" + any + "( first)?( (as|in|to|on|under) .+)?", "sla" + any + "( (wel|eerst))?" + any + " op" + any + "( (als|in|naar|onder) .+)?", "bewaar" + any + "( (wel|eerst))?" + any + "( (als|in|naar|onder) .+)?",
        "(saving|opslaan|op slaan|bewaren)" + any + "( (als|in|naar|onder) .+)?",
        "(do not|don't|dont|not|never) (discard|trash|lose|throw)" + any + "( away)?" + any, "throw nothing away", "(lose|discard) nothing", nothing + " (meer )?weggooien" + any, "gooi" + any + ' ' + nothing + any + " weg" + any,
        "(mag|kan|moet)" + any + ' ' + nothing + any + " (weg|weggooien)" + any}.join('|');
    static const QRegularExpression leave("^(?!.*\\b(ze|die|deze)\\b.*\\bmag\\b)" + first.mid(1) + "(" + QStringList{
        "(do not|don't|dont|not|never|no need to|you don't have to|there's no need to) (save|keep)" + any, "(save|keep) nothing", "(no|not) saving" + any, close + any + " without saving" + any, "without saving" + any,
        "(discard|trash)" + any, "throw" + any + " away" + any,
        nothing + " (meer )?(opslaan|op slaan|bewaren)" + any, "(opslaan|bewaren) (is|hoeft) niet( (nodig|meer))?" + any, "(hoeft|moet) niet (opgeslagen|bewaard|opslaan|bewaren)( te)?( worden)?" + any,
        "(je )?hoeft" + any + " niet" + any + " (op te slaan|te bewaren)" + any, "(dat|dit|het|die|deze|(de|die|deze|mijn) (wijzigingen|veranderingen)) hoef je" + any + " niet" + any + " (op te slaan|te bewaren)" + any, "sla" + any + ' ' + nothing + any + " op" + any, "bewaar" + any + ' ' + nothing + any,
        "(" + close + any + " )?zonder" + any + " (op te slaan|opslaan|op slaan|te bewaren)" + any + "( af)?", "gooi" + any + " weg" + any, "weggooien" + any, "mag( (maar|wel|gewoon|nu|even))* weg" + any, "weg ermee"}.join('|') + ")$"),
        save(first + "((wel|toch|eerst|first|do) )*(" + saves + ")( (" + saves + "))*$"),
        // "Don't! Save it!" and "Nee, niks. Opslaan." With the signs gone those say the opposite.
        broken("\\b(don'?t|do not|no|not|never|niet|niets|niks)\\s*[^\\p{L}\\p{N}\\s']+\\s*(?=(save|saving|keep|opslaan|op slaan|bewaren)\\b)", QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    const QString plain = said.contains('?') ? QString() : wordsOf(said);
    const bool leaves = leave.match(plain).hasMatch(), keeps = save.match(plain).hasMatch();
    if (!plain.isEmpty() && broken.match(QString(said).replace(QChar(0x2019), '\'')).hasMatch())
        return leaves || keeps ? Saving::Save : Saving::Unsaid;
    return leaves ? Saving::Leave : keeps ? Saving::Save : Saving::Unsaid;
}

static QStringList apartFromSaving(const QString &said) {
    static const QRegularExpression between("[,.;:!]+\\s*|\\s+(?:and|but|en|maar)\\s+|\\s+(?=(?:without|zonder)\\b)", QRegularExpression::CaseInsensitiveOption);
    return said.split(between, Qt::SkipEmptyParts);
}

Instant::Saving Instant::savingIn(const QString &said) {
    // "Gooi maar weg" is one thing, and has a "maar" in it.
    Saving all = saving(said);
    if (all != Saving::Unsaid)
        return all;
    for (const QString &part : apartFromSaving(said))
        if (const Saving one = saving(part); one != Saving::Unsaid)
            all = one;
    return all;
}

QString Instant::withoutLeaving(const QString &said, QString *leaving) {
    const QStringList parts = said.contains('?') ? QStringList() : apartFromSaving(said);
    if (parts.size() != 2)
        return {};
    const bool first = saving(parts[0]) == Saving::Leave;
    if (first == (saving(parts[1]) == Saving::Leave))
        return {};
    *leaving = parts[first ? 0 : 1].trimmed();
    return parts[first ? 1 : 0].trimmed();
}

bool Instant::saysWhereToSave(const QString &said) {
    static const QRegularExpression where("\\b(as|in|to|on|under|als|naar|onder)\\b");
    return saving(said) == Saving::Save && where.match(wordsOf(said)).hasMatch();
}

bool Instant::speaksOfSaving(const QString &said) {
    static const QRegularExpression words("\\b(save|saving|keep|opslaan|op te slaan|op slaan|opgeslagen|sla\\b.*\\bop|bewaar|bewaren|bewaard)\\b");
    return words.match(wordsOf(said)).hasMatch();
}

bool Instant::isSure(const QString &said) {
    static const QRegularExpression sure("^((yes|yeah|yep|ja|jawel|omargo) )*((i'm|i am)( (very|quite|really|absolutely))? sure|(ik )?weet( ik)?( het)? (heel )?zeker|heel zeker)( (yes|ja|hoor|omargo))*$");
    return sure.match(wordsOf(said)).hasMatch();
}

bool Instant::isCancel(const QString &said) {
    static const QRegularExpression cancel("^((no|nee|ok|oke|oké|okay|please|omargo) )*(cancel|annuleer|annuleren)( (it|that|please|maar|het|dat|omargo))*$");
    return cancel.match(wordsOf(said)).hasMatch();
}

QString Instant::signInPlace(const QString &said) {
    static const QString place("((?: [\\p{L}\\p{N}.'’-]+){1,5})"), until("(?=\\s*(?:$|[,;:!?\\n]|\\.(?:\\s|$)| (?:and|then|en|dan|so|zodat|want|because|using|met|with|und|et|y)\\b))"),
        doing("(?:(?:sign|log)(?:ged)?(?: (?:me|us))?[ -]?in|log(?:ged)?(?: me)? on|inloggen|in te loggen|aanmelden|aan te melden|einloggen|anmelden)");
    static const QRegularExpression::PatternOptions loose = QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption;
    static const QRegularExpression after("\\b" + doing + "(?: (?:please|now|nu|even|maar))*(?: (?:to|at|on|into|onto|bij|op|in|voor|for|bei))" + QString(place).replace("}", "}?") + until, loose),
        between("\\b(?:log|meld|logge?|melde?)(?: (?:me|mij|ons|even|maar|nu|mich|uns|bitte))* (?:bij|op|voor|in|bei)" + QString(place).replace("}", "}?") + "(?: (?:maar|even|nu))? (?:in|aan|ein|an)\\b", loose),
        before("\\b(?:bij|op|at|bei)" + QString(place).replace("}", "}?") + " " + doing + "\\b", loose);
    QStringList places;
    for (const QRegularExpression &way : {after, between, before})
        for (auto it = way.globalMatch(said); it.hasNext();)
            places << it.next().captured(1).trimmed();
    return places.join(' ');
}

Instant::Noted Instant::noted(const QString &said, bool logging, bool busy) {
    const QString whole = said.simplified();
    // That has its mark already, and is for the AI as well.
    if (!DebugLog::complaint(whole).isEmpty())
        return {};
    if (isForTheLog(whole))
        return {whole};
    if (!logging)
        return {};
    constexpr auto options = QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption | QRegularExpression::DotMatchesEverythingOption;
    // What a speech model makes of "log" now and then.
    static const QRegularExpression form("^(?<before>.{0,40}?)\\b(?:log ?(?:that|this|it|dat|dit|het)|(?:lock|look|logged|blog) ?(?:that|dat)|(?:lock|logged|blog) this(?=\\W*$))\\b(?: in(?:to)? (?:the |your |de |het |je )?(?:debug ?)?log(?:boek)?\\b)?(?<after>.*)$", options),
        greeting("^(?:(?:omargo|hey|hé|hee|oh|ok|okay|oké|please|and|en|but|maar|now|nu|can you|could you|kun je|kan je|wil je|i want you to)\\b\\W*)*$", options),
        polite("^\\W*(?:(?:please|now|for me|thanks|thank you|omargo|even|maar|alsjeblieft|graag|nu|voor me)\\b\\W*)*$", options),
        goesOn("^\\s*(?:[.,;:!?…–—-]+\\s*)?(?:(?:and then|and|then|but|en dan|en|dan|maar)\\b\\W*)?", options),
        tells("^(?:because |omdat |want )?(?:it|you|omargo|something|that|this|there|hij|je|het|dat|dit|er|iets)(?:'s|’s)?\\b", options),
        elsewhere("\\b(?:in|into|on|to|op|naar) (?:the|my|this|that|a|de|het|mijn|deze|dit|een) (?!log\\b|debug)[\\w-]+\\W*$", options),
        mistaken("\\b(?:wrong|mistakes?|errors?|again|fail(?:s|ed)?|not|\\w+n['’]t|mis|fout|verkeerd|niet|weer)\\b", options);
    const auto match = form.match(whole);
    if (!match.hasMatch())
        return {};
    const QString before = match.captured("before").trimmed(), after = match.captured("after");
    const bool first = greeting.match(before).hasMatch();
    // "Stop. Log that.", or "no, log that" at a question: that counts too.
    if (!first && word(before) == Word::None)
        return {};
    const QString own = first ? QString() : before;
    if (polite.match(after).hasMatch())
        return {whole, own};
    const auto on = goesOn.match(after);
    const QString more = after.mid(on.capturedEnd()).trimmed();
    // What was wrong, in their own words.
    if (tells.match(more).hasMatch() && (busy || !elsewhere.match(more).hasMatch() || mistaken.match(more).hasMatch()))
        return {whole, own};
    if (!on.captured().trimmed().isEmpty())
        return {whole, own.isEmpty() ? more : own};
    return busy ? Noted{whole, own} : Noted();
}

bool Instant::isAddressed(const QString &said) { return calling().match(said).hasMatch(); }

bool Instant::beginsWithNo(const QString &said) {
    static const QRegularExpression no("^\\W*((oh|ah|hey|hé|nou|ok|oké|okay)\\W+)?(no|nope|don't|do not|not (that|this|the|those|there)|nee|niet|nein|non|stop|wait|wacht|warte)\\b",
                                       QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    return no.match(QString(said).remove(calling()).replace(QChar(0x2019), '\'')).hasMatch();
}

Instant::SignIn Instant::signIn(const QString &said) {
    static const QRegularExpression::PatternOptions loose = QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption;
    // A full stop in "example.com" ends nothing.
    static const QRegularExpression pause("[!?…;,:\\n]+|\\.(?=\\s|$)|\\s[-–—]+\\s"), next("\\b(and|then|en|daarna|und|et|puis|y|luego|e|poi)\\b", loose),
        forgets("\\b(don't forget( to)?|do not forget( to)?|remember to|vergeet niet( om)?( te)?|niet vergeten|vergiss nicht)\\b", loose),
        // "Log me in", "log bij de webshop in", "melde dich an". "Log the hours in the sheet"
        // is about something else.
        signs("\\b((sign|log)( (me|us|yourself|please|just|back|right|now|on))* in(to)?|log(in| on)( to)?|inloggen|in te loggen|ingelogd worden|aanmelden|aan te melden"
              "|log( (me|mij|ons|jezelf|eens|even|maar|nu|dan|gewoon|alsjeblieft|hier|daar|er|voor|toch|weer|zelf|niet|nooit))*( (bij|op|voor)( [\\w.'-]+){1,4})? in"
              "|meld( (me|mij|ons|je|jezelf|eens|even|maar|nu|dan|gewoon|alsjeblieft|hier|daar|er|toch|weer|niet|nooit))*( (bij|op|voor)( [\\w.'-]+){1,4})? aan"
              "|einloggen|anmelden|logge?( (mich|uns|dich|bitte|mal|jetzt|nicht))*( bei( [\\w.'-]+){1,4})? ein|melde?( (mich|uns|dich|bitte|mal|jetzt|nicht))*( bei( [\\w.'-]+){1,4})? an"
              "|connecte([- ](toi|moi|nous))?|se connecter|me connecter|iniciar? sesión|entrar en mi cuenta|accedi|fare l'accesso|entra na minha conta)\\b", loose),
        no("\\b(no|not|never|cannot|without|\\w+n't|dont|nee|niet|nooit|geen|zonder|hoeft|nein|nicht|nie|ohne|keine?|ne|pas|jamais|sans|nunca|sin|non|mai|senza|não|nem|sem)\\b", loose),
        // They do it themselves.
        self("\\b(let me|allow me|laat (me|mij)|lass mich)\\b|\\b(i|we)('ll| will| can|'m| am| are|'re| have| had| already| always)\\b|\\b(myself|ourselves|zelf|selbst)\\b|\\bik (ga|kan|zal|heb|ben|log|meld)\\b|\\bich (werde|kann|bin|logge|melde)\\b", loose),
        // A question, a condition, or what somebody else says.
        about("\\b(how|where|why|when|what|which|who|whether|if|before|after|until|unless|once|while|did|do i|do we|does|have you|should i|should we|must i|can i|may i|is|are|was|were"
              "|asks?|asked|wants|wanted|tells?|told|says?|said|keeps?|hoe|waar|waarom|wanneer|wat|welke|wie|of|als|voordat|voor ik|nadat|zodra|totdat|tenzij|terwijl|heb je|moet ik|moeten we|mag ik|kan ik"
              "|vraagt|vroeg|wil dat|zegt|zei|blijft|wie|wo|warum|wann|was|ob|wenn|bevor|nachdem|sobald|muss ich|soll ich|kann ich|comment|où|pourquoi|quand|si|cómo|dónde|cuando|come|dove|perché)\\b", loose),
        later("\\b(when|once|after|before|until|later|tomorrow|tonight|every time|always|never mind|wanneer|zodra|nadat|voordat|straks|later|morgen|vanavond|altijd|steeds|elke keer|iedere keer|wenn|sobald|später|immer)\\b", loose),
        // Something to write down, to find or to tell.
        other("\\b(remind|note|reminder|write|type|search|find|look up|say|mail|email|tell|explain|show|read|reply|add|herinner|noteer|notitie|schrijf|typ|zoek|zeg|vertel|leg|lees|antwoord|schreib|such|sag|erklär)\\b", loose),
        presses("\\b(press|click|hit|tap|push|klik|druk|tik|klick|drück)\\w*\\b", loose),
        // "The login page", and "the login button" when nobody says to press it.
        thing("^[- ]?(page|screen|form|window|button|link|field|details|data|name|code|problem|error|pagina|scherm|formulier|venster|knop|veld|gegevens|naam|probleem|seite|fenster|feld|knopf"
              "|fail|works?\\b|went|is|was|doesn't|didn't|isn't|ging|gaat|lukt|werkt|mislukt|klappt|geht)\\w*", loose),
        one("\\b(my|the|your|his|her|our|a|an|this|that|mijn|de|het|een|jouw|ons|deze|dit|dat|mein|der|die|das)\\s*$", loose),
        button("\\b(inlogknop|aanmeldknop|login ?knop|anmeldeknopf)\\b", loose);
    SignIn wish = SignIn::Unsaid;
    for (const QString &sentence : QString(said).replace(QChar(0x2019), '\'').remove(calling()).split(pause, Qt::SkipEmptyParts)) {
        const QString all = QString(sentence).remove(forgets).simplified();
        qsizetype start = 0;
        for (const QString &part : all.split(next)) {
            const QString before = all.left(start);
            start = all.indexOf(part, start) + part.size();
            const bool pressed = presses.match(part).hasMatch();
            auto found = signs.match(part);
            if (!found.hasMatch() && pressed)
                found = button.match(part);
            if (!found.hasMatch())
                continue;
            const QString front = part.left(found.capturedStart()), rest = part.mid(found.capturedEnd());
            const bool onlyNamed = !pressed && (thing.match(rest).hasMatch() || one.match(front).hasMatch() || rest.startsWith('.') || front.endsWith('.'));
            // "Don't go there and sign in" says no to both of them.
            if (!onlyNamed && (no.match(before + part).hasMatch() || self.match(part).hasMatch()))
                wish = SignIn::Denied;
            else if (!onlyNamed && !about.match(before + ' ' + front).hasMatch() && !later.match(rest).hasMatch() && !other.match(front).hasMatch())
                wish = SignIn::Asked;
        }
    }
    return wish;
}

Instant::Recording Instant::recording(const QString &said) {
    static const QRegularExpression::PatternOptions loose = QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption;
    static const QRegularExpression records("\\b(record(ing)?|capture|screen ?cast|opnemen|opname|schermopname|filmen|aufnehmen|aufnahme|bildschirmaufnahme|enregistre\\w*|graba\\w*)\\b|\\bfilm (my |the |this |mijn |het |de |dit )?(whole |hele )?(screen|display|monitor|desktop|scherm|beeldscherm|bureaublad)\\b|\\bneem\\b.*\\bop\\b|\\bnimm\\b.*\\bauf\\b", loose),
        screen("\\b(screen|display|monitor|desktop|video|screen ?cast|scherm|beeldscherm|bureaublad|schermopname|bildschirm\\w*|écran|pantalla)\\b", loose),
        // To end one, or to leave it, is no wish for another.
        no("\\b(no|not|never|stop|end|finish|without|\\w+n't|dont|nee|niet|nooit|geen|zonder|stoppen|beëindig|nein|nicht|kein\\w*|stopp\\w*|pas|arrête\\w*|para)\\b", loose),
        voice("\\b(microphone|mic|voice|narrat\\w*|commentary|talk(ing)?|speak(ing)?|microfoon|stem|praat|praten|vertel\\w*|commentaar|mikrofon|stimme|micro|microphones?|micr[oó]fono|voix|voz)\\b", loose);
    static const QRegularExpression pause("[.!?…;\\n]+");
    static const QRegularExpression mute("\\b(mute|unplug|demp|dempen)\\b", loose),
        off("^\\W*((is|be|should|must|stays?|moet|mag|blijft|maar|even|please|turned|switched) )*(off|out(?! loud)|muted|uit|weg|dicht|aus|gedempt)\\b", loose),
        // How it has to sound, or when it is over, is a part of asking for one.
        soundless("\\b(without|no|zonder|geen|ohne|kein\\w*) (?=((the|any|my|het|de|mijn) )?(sound|audio|geluid|ton)\\b)", loose),
        voiceless("\\b(without|no|zonder|geen|ohne|kein\\w*) (?=((the|any|my|het|de|mijn) )?(microphone|mic|voice|microfoon|stem|commentary|commentaar|mikrofon|stimme)\\b)", loose),
        ending("(?:,|\\b(?:and|then|en|daarna|dan|und)\\b)[^,]*?\\b(?:stop|end|finish|stoppen|beëindig\\w*|stopp\\w*)\\b.*$|\\b(?:until|till|tot(?:dat)?|bis)\\b.*$", loose),
        ends("\\b(stop|end|finish|stoppen|beëindig\\w*|stopp\\w*)\\b", loose),
        asks("^\\W*((ok|okay|oké|hey|hé|omargo|and|so|en|dus)\\b\\W*)*(how|where|what|which|why|hoe|waar|wat|welke|waarom|wie|wo|warum)\\b", loose);
    Recording wish;
    for (const QString &sentence : QString(said).replace(QChar(0x2019), '\'').split(pause, Qt::SkipEmptyParts)) {
        QString asked = sentence;
        if (const auto end = ending.match(sentence); end.hasMatch() && records.match(sentence.left(end.capturedStart())).hasMatch() && screen.match(sentence.left(end.capturedStart())).hasMatch())
            asked.truncate(end.capturedStart());
        // The last they say of the microphone counts.
        if (const auto microphone = voice.match(sentence); microphone.hasMatch()) {
            wish.silent = no.match(QString(asked).remove(soundless)).hasMatch() || no.match(sentence.mid(asked.size()).remove(ends)).hasMatch() || mute.match(sentence).hasMatch()
                || off.match(sentence.mid(microphone.capturedEnd())).hasMatch();
            wish.microphone = !wish.silent;
        }
        if (!records.match(asked).hasMatch() || !screen.match(asked).hasMatch() || asks.match(asked).hasMatch())
            continue;
        const bool refuses = no.match(asked.remove(soundless).remove(voiceless)).hasMatch();
        // "Record the screen. Stop the recording when you are done."
        if (refuses && wish.asked && !no.match(QString(asked).remove(ends)).hasMatch())
            continue;
        wish.denied = refuses;
        wish.asked = !refuses;
    }
    return wish;
}

Instant::Closing Instant::closing(const QString &said) {
    static const QRegularExpression::PatternOptions loose = QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption;
    static const QRegularExpression pause("[!?…;,:\\n]+|\\.(?=\\s|$)|\\s[-–—]+\\s|\\b(and|then|en|daarna|dan|und)\\b", loose),
        closes("\\b(close|sluit(en)?|afsluiten|af te sluiten|te sluiten|dichtdoen|dicht (doen|maken)|schließen?|schliess(e|en)?|zumachen)\\b", loose),
        shuts("\\bshut\\b(?=.* (window|app|program|browser)\\b)|\\b(doe|maak)\\b(?=.*\\bdicht\\b)|\\b(mag|kan)\\b(?=.* dicht\\b)|\\bmach\\b(?=.*\\bzu\\b)", loose),
        no("\\b(no|not|never|cannot|without|\\w+n't|dont|nee|niet|nooit|geen|zonder|hoeft|nein|nicht|nie|kein\\w*)\\b", loose),
        // More than one, a part of one, a question, or something they do themselves.
        other("\\b(all|both|every\\w*|each|windows|apps|other|others|rest|tabs?|tabblad(en)?|(web ?)?(page|site|pagina|seite)s?|file|document|account|dialog|popup|menu|alle|alles|allebei|beide|vensters|andere|bestand|to|by|enough|up|friend|deal|call"
              "|how|where|why|when|what|which|who|if|before|after|until|unless|once|while|did|does|i|i'll|i'm|we|he|she|they|is|are|was|were|hoe|waar|waarom|wanneer|wat|welke|wie|als|of|voordat|nadat|zodra|totdat|ik|hij|zij|wij"
              "|wenn|bevor|nachdem|ich|wie|warum|later|straks|später|remind|write|type|say|search|schrijf|typ|zeg|zoek)\\b", loose),
        filler("\\b(ok|okay|oke|oké|well|yes|yeah|ja|hey|hé|omargo|can|could|will|would|you|please|go ahead|just|as well|also|too|again|for me|for now|now|down|thanks|thank you|alright|right|so|great|excellent|perfect|good"
               "|kun|kan|kunt|wil|wilt|mag|je|jij|u|even|eens|maar|ook|wel|gewoon|graag|alsjeblieft|alstublieft|voor mij|hoor|nu|goed|prima|bedankt|dicht|af|doe|maak|bitte|mal|du|kannst|jetzt|zu|mach|auch)\\b", loose),
        shutting("\\bshut\\b", loose);
    // "Close Firefox. No, I mean Chromium."
    static const QRegularExpression takesBack("^\\W*((oh|sorry|wait|wacht|ach|oeps|oops|hm+)\\b\\W*)*(no|nope|nee|nein|non)\\W*$", loose);
    // "Without saving" says how, and doesn't take the closing back.
    QString leaving;
    const QString rest = withoutLeaving(said, &leaving);
    Closing wish;
    QString before;
    const QString all = QString(rest.isEmpty() ? said : rest).replace(QChar(0x2019), '\'');
    for (qsizetype at = 0; at < all.size();) {
        const auto between = pause.match(all, at);
        const QString sentence = all.mid(at, between.hasMatch() ? between.capturedStart() - at : -1);
        at = between.hasMatch() ? between.capturedEnd() : all.size();
        const QString earlier = before;
        // A small word goes on with the same sentence, and anything else ends it.
        before = between.hasMatch() && !between.captured(1).isEmpty() ? before + sentence + ' ' : QString();
        if (takesBack.match(sentence).hasMatch())
            wish = {false, true, {}};
        if (!closes.match(sentence).hasMatch() && !shuts.match(sentence).hasMatch())
            continue;
        const QString called = QString(sentence).remove(closes).remove(shutting).remove(filler).simplified();
        static const QRegularExpression letter("\\w", QRegularExpression::UseUnicodePropertiesOption);
        // "Don't press Save and close" is about a button, and "don't save it and close the
        // editor" says what to close.
        if (no.match(sentence).hasMatch() || (!letter.match(called).hasMatch() && no.match(earlier).hasMatch()))
            wish = {false, true, {}};
        else if (!other.match(sentence).hasMatch() && called.count(' ') < 5)
            wish = {true, false, called};
    }
    return wish;
}

bool Instant::wantsToKnow(const QString &said) {
    // A full stop in "github.com" or "3.5" ends nothing.
    static const QRegularExpression question("(?:[^.!?？…]|\\.(?!\\s|$))++[?？]", QRegularExpression::UseUnicodePropertiesOption),
        request("^\\W*(?:(?:omargo|hey|hé|okay|ok|oké|well|yeah|yes|and|so|now|then|also|maybe|please|nou|ja|en|dus|dan|ook|und|et|y)\\b\\W*)*"
                "(?:(?:can|can't|could|couldn't|will|won't|would|shall) (?:you|we)|would it be possible|(?:kun|kan|kunt|wil|wilt|zou|zullen) (?:je|jij|u|we)|(?:kannst|könntest|würdest|willst) du"
                "|(?:peux|pourrais|veux)[- ]tu|tu (?:peux|pourrais)|(?:puedes|podrías))\\b"
                "(?!(?: (?:please|maybe|also|just|even|eens|misschien|ook|nog|me|mij|ons|dat|dit|het|mir))* (?:tell|explain|hear|see|(?:check|find out) (?:if|whether|what|when|where|how)"
                "|vertellen|uitleggen|zeggen|zien|horen|(?:kijken|checken|nakijken) (?:of|wat|wanneer|waar|hoe)|sagen))",
                QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    for (auto questions = question.globalMatch(said); questions.hasNext();)
        if (!request.match(questions.next().captured()).hasMatch())
            return true;
    return false;
}

bool Instant::asksWhetherRight(const QString &said) {
    static const QRegularExpression right("\\b(?:correct(?:ly|ed)?|right|okay|ok|good|done|finished|complete|work(?:ed)?|succeed(?:ed)?|sure|fixed|klopt|kloppen|goed|juist|klaar|gelukt|zeker|gefixt"
                                          "|richtig|korrekt|fertig|geklappt|sicher|juste|fini|marché|sûr|correcto|correcta|bien|listo|seguro)\\b",
                                          QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    // "Good, what is next?" and "what is a good name?" are about something else.
    static const QRegularExpression before("^(?:(?:omargo|okay|ok|oké|good|great|right|nice|thanks|so|and|but|now|well|yes|yeah|goed|mooi|top|dus|en|maar|nou|ja|und|aber|et|mais|y)[,.!\\s]+)+", QRegularExpression::CaseInsensitiveOption),
        open("^(?:what|which|who|where|when|why|how|wat|welke?|wie|waar|wanneer|waarom|hoe|welche[rs]?|warum|wann|quel(?:le)?s?|comment|pourquoi|quand|qué|cuál|cómo|cuándo)\\b",
             QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    const QString text = said.simplified(), rest = QString(text).remove(before);
    return text.count(' ') < 10 && wantsToKnow(text) && !open.match(rest).hasMatch() && right.match(rest).hasMatch();
}

bool Instant::announcesWords(const QString &said) {
    // Not "what does it type" or "my blood type": only as something to do.
    static const QRegularExpression announces("(?:^|[,.;:!?]\\s*|\\b(?:and|then|to|please|just|now|okay|ok|oké|you|en|dan|even|nu|graag|wil je|und|et)\\s+)"
                                              "(?:(?:type|write|enter|dictate|typ|type|schrijf|tik|schreib|tippe|écris|tape|escribe)"
                                              "(?: (?:this|that|the following|this text|this down|down|in|dit|dat|deze tekst|het volgende|op|das|folgendes|ceci|esto))?"
                                              "|(?:type|write|put|enter|say|typ|type|schrijf|zet|zeg) (?:the following|this text|the following text|het volgende|deze tekst|de volgende tekst))\\s*[.:,…-]*$",
                                              QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    return announces.match(said.trimmed()).hasMatch();
}

bool Instant::asksForWords(const QString &answer) {
    static const QRegularExpression asks("\\b(?:what(?: exactly)?|(?:what|which) (?:text|words|message|sentence)) (?:should|shall|do you want|would you like|can|may) (?:me|i|omargo)(?: to)? (?:type|enter)\\b(?! (?:about|with))[^.!?]*\\?"
                                         "|\\b(?:wat|welke (?:tekst|woorden|zin)) (?:moet|zal|mag|kan) ik (?:daar |er |hier |voor je |precies )*(?:\\w+ )*?(?:typen|intypen|invullen)\\b[^.!?]*\\?",
                                         QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    return asks.match(answer).hasMatch();
}

bool Instant::isUnfinished(const QString &said) {
    static const QRegularExpression more("(,|-|…|\\.\\.\\.|\\b(and|or|but|the|a|an|to|in|on|at|of|for|with|from|then|that|because|if|when|my|en|of|maar|de|het|een|naar|op|aan|van|voor"
                                         "|met|uit|dan|dat|die|omdat|als|mijn|und|oder|aber|der|die|das|ein|eine|zu|im|auf|mit|von|für|et|ou|mais|le|la|les|un|une|à|dans|sur|avec|pour"
                                         "|y|o|pero|el|los|las|una|en|con|para))\\W?$",
                                         QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    static const QRegularExpression whole("[.!?]$");
    const QString text = said.trimmed();
    if (announcesWords(text))
        return true;
    // Whisper puts a full stop behind everything, also behind "open the."
    return more.match(text).hasMatch() && !(whole.match(text).hasMatch() && text.count(' ') > 6);
}
