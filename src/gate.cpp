#include "gate.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>

#include <algorithm>
#include <utility>

#include <xkbcommon/xkbcommon.h>

#include "apps.h"
#include "commandline.h"
#include "input.h"
#include "labels.h"
#include "programfile.h"

namespace {

using Step = Gate::Step;
using Verdict = Gate::Verdict;

Verdict go(const QString &kind = "step") { return {Gate::Go, kind, {}, {}}; }

// ---- Which app it is ----

// "org.mozilla.Thunderbird" as org, mozilla and thunderbird.
QStringList parts(const QString &appClass) {
    static const QRegularExpression between("[^\\p{L}\\p{N}]+");
    return appClass.toLower().split(between, Qt::SkipEmptyParts);
}

bool hasPart(const Window &window, const QSet<QString> &names) {
    const QStringList all = parts(window.appClass);
    return std::any_of(all.begin(), all.end(), [&](const QString &part) { return names.contains(part); });
}

bool isBrowser(const Window &window) {
    static const QSet<QString> names{"chromium", "chrome", "firefox", "librewolf", "brave", "vivaldi", "edge", "msedge", "zen", "floorp",
                                     "opera", "epiphany", "falkon", "qutebrowser", "helium", "thorium", "waterfox", "ladybird", "mullvad",
                                     "torbrowser", "navigator", "cromite", "konqueror", "browser"};
    return hasPart(window, names);
}

// A web page names itself last: "Inbox (3) - Gmail - Chromium".
bool isSite(const Window &window, const QSet<QString> &names) {
    if (!isBrowser(window))
        return false;
    static const QRegularExpression between("\\s+[-–—|·•:]\\s+|\\s*[|·•]\\s*");
    for (const QString &piece : window.title.toLower().split(between, Qt::SkipEmptyParts)) {
        QString name = piece.trimmed();
        name.remove(QRegularExpression("^\\(\\d+\\+?\\)\\s*"));
        if (names.contains(name))
            return true;
    }
    return false;
}

bool isChat(const Window &window) {
    static const QSet<QString> apps{"slack", "discord", "discordcanary", "vesktop", "webcord", "legcord", "armcord", "equibop", "telegram",
                                    "telegramdesktop", "signal", "whatsapp", "whatsie", "zapzap", "element", "nheko", "fractal", "cinny", "fluffychat",
                                    "teams", "messenger", "mattermost", "rocketchat", "zulip", "skype", "hexchat", "polari", "konversation",
                                    "quassel", "dino", "gajim", "pidgin", "beeper", "ferdium", "rambox", "franz", "messages", "wechat",
                                    "viber", "jami", "simplex", "threema", "caprine", "tuba", "halloy", "chatty", "wire", "qq"};
    static const QSet<QString> sites{"whatsapp", "whatsapp web", "slack", "discord", "telegram", "telegram web", "messenger", "facebook",
                                     "microsoft teams", "google chat", "google messages", "messages", "element", "mattermost", "zulip",
                                     "signal", "instagram", "instagram • direct", "linkedin", "messaging", "reddit chat", "skype"};
    return hasPart(window, apps) || isSite(window, sites);
}

// All of the window is for mail, also when it is a web app.
bool isMailApp(const Window &window) {
    static const QSet<QString> apps{"thunderbird", "betterbird", "geary", "evolution", "kmail", "kmail2", "mailspring", "claws", "sylpheed",
                                    "trojita", "mail", "outlook", "protonmail", "hey", "gmail", "tutanota", "tuta", "bluemail", "fastmail"};
    return hasPart(window, apps);
}

bool isMail(const Window &window) {
    static const QSet<QString> sites{"gmail", "outlook", "proton mail", "fastmail", "hey", "yahoo mail", "tuta mail", "icloud mail", "zoho mail"};
    return isMailApp(window) || isSite(window, sites);
}

// Where what is taken out is a part of a text, a table or a drawing, and Ctrl+Z
// brings it back.
bool isDocument(const Window &window) {
    static const QSet<QString> apps{"libreoffice", "soffice", "onlyoffice", "desktopeditors", "abiword", "gnumeric", "calligrawords", "calligrasheets",
                                    "calligrastage", "wps", "wpp", "plain", "omawrite", "gedit", "texteditor", "mousepad", "xed", "featherpad", "leafpad",
                                    "gimp", "inkscape", "krita", "omasnap", "hype", "xournalpp", "pinta", "mypaint", "kolourpaint", "rnote"};
    static const QSet<QString> sites{"google docs", "google sheets", "google slides", "google documenten", "google spreadsheets", "google presentaties"};
    // A table or a record that goes from a database is gone.
    static const QRegularExpression database("office[ .-]*base\\b", QRegularExpression::CaseInsensitiveOption);
    if (database.match(window.appClass).hasMatch() || database.match(window.title).hasMatch())
        return false;
    // By itself, such a name is the page with the list of all of them.
    return hasPart(window, apps) || (isSite(window, sites) && !sites.contains(window.title.section(QRegularExpression("\\s+[-–—]\\s+"), 0, 0).trimmed().toLower()));
}

// Where a click or a drag draws, and nothing gets sent, sold or published. What the AI
// calls a place there is a part of its drawing: the post of a fence.
bool isDrawing(const Window &window) {
    static const QSet<QString> apps{"pinta", "gimp", "krita", "inkscape", "mypaint", "drawing", "kolourpaint", "tuxpaint", "rnote", "xournalpp", "omasnap", "satty", "swappy", "libreoffice-draw", "synfig", "pencil2d"};
    return hasPart(window, apps) || window.appClass.compare("libreoffice-draw", Qt::CaseInsensitive) == 0;
}

// Except for what isn't in the document, but around it.
bool isForGood(const QString &words) {
    static const QRegularExpression said("\\b(files?|bestand\\w*|datei\\w*|fichiers?|archivos?|templates?|sjablo\\w+|vorlagen?|macros?|makro\\w*|versions?|versies?"
                                         "|permanent\\w*|definiti\\w+|endgültig|for good|undone|(able to|can(no|')?t) undo|records?|database|ongedaan|rückgängig|trash|prullenbak|papierkorb|corbeille|papelera"
                                         "|(recycle )?bin|accounts?|passwords?|document|spreadsheet|presentation|presentatie|dokument)\\b",
                                         QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    return said.match(words).hasMatch();
}

bool isFileManager(const Window &window) {
    static const QSet<QString> apps{"folio", "nautilus", "dolphin", "thunar", "nemo", "pcmanfm", "caja", "krusader", "doublecmd", "spacefm",
                                    "files", "cosmicfiles", "gwenview", "loupe", "shotwell", "digikam", "nomacs", "marlin", "peony"};
    static const QSet<QString> sites{"google drive", "dropbox", "onedrive", "google photos", "google foto's", "icloud drive"};
    return hasPart(window, apps) || isSite(window, sites);
}

// Editors with a terminal inside.
bool isWorkshop(const Window &window) {
    static const QSet<QString> apps{"code", "codium", "vscodium", "cursor", "windsurf", "zed", "jetbrains", "kate", "kdevelop", "builder",
                                    "antigravity", "kiro", "trae", "positron", "rstudio", "studio", "emacs", "lapce", "theia"};
    return hasPart(window, apps);
}

bool isSettingsApp(const Window &window) {
    static const QRegularExpression name("control-?center|systemsettings|system-config|kcmshell|gnome\\.settings|cosmicsettings|settings-manager"
                                         "|cinnamon-settings|lxqt-config|tweaks|dconf-editor|connection-editor|blueman|gufw|firewall|timeshift"
                                         "|gparted|diskutility|partitionmanager|nvidia-settings|seahorse",
                                         QRegularExpression::CaseInsensitiveOption);
    static const QSet<QString> pages{"settings", "instellingen", "einstellungen", "paramètres", "configuración", "configurações", "impostazioni"};
    return name.match(window.appClass).hasMatch() || isSite(window, pages);
}

// It asks for a password or a key, or says that something wants more rights.
bool isKeyPrompt(const Window &window) {
    static const QRegularExpression name("pinentry|gcr-prompter|askpass|polkit|policykit|kwallet|hyprlock|swaylock|gtklock|keyring|gnome-ssh"
                                         "|lxqt-sudo|kdesu|gksu",
                                         QRegularExpression::CaseInsensitiveOption);
    return name.match(window.appClass).hasMatch();
}

bool isOmargo(const Window &window) { return parts(window.appClass).contains("omargo"); }

// What a site calls itself at the end of its title, "Mail - Robin - Outlook", when
// that is in its address as well: outlook.office.com. A page may write anything in
// its title.
QString siteName(const QString &host, const QString &title) {
    static const QRegularExpression between("\\s+[-–—|·•:]\\s+|\\s*[|·•]\\s*");
    // How many messages there are is no part of the name.
    static const QRegularExpression count("^\\s*[(\\[]\\d+\\+?[)\\]]\\s*");
    const QStringList pieces = QString(title).remove(count).split(between, Qt::SkipEmptyParts);
    const QStringList names = host.toLower().split('.');
    for (auto piece = pieces.rbegin(); piece != pieces.rend(); ++piece) {
        const QStringList words = Labels::words(*piece);
        if (!words.isEmpty() && std::all_of(words.begin(), words.end(), [&](const QString &word) { return names.contains(word); }))
            return piece->trimmed();
    }
    return {};
}

// What to call it: "Thunderbird" for org.mozilla.Thunderbird.
QString appName(const Window &window) {
    static const QRegularExpression webApp("^[a-z-]+?-(.+?)__.*$", QRegularExpression::CaseInsensitiveOption);
    static const QSet<QString> general{"desktop", "app", "application", "client", "main", "gui"};
    if (!window.appName.isEmpty())
        return Labels::shown(window.appName, 40);
    QString name = window.itsApp();
    if (const auto site = webApp.match(name); site.hasMatch()) {
        name = site.captured(1);
        if (const QString own = siteName(name, window.title); !own.isEmpty())
            return Labels::shown(own, 40);
        return Labels::shown(name.startsWith("www.") ? name.mid(4) : name, 40);
    }
    if (name.contains('.') && !name.contains(' ')) {
        QStringList pieces = name.split('.', Qt::SkipEmptyParts);
        while (pieces.size() > 1 && general.contains(pieces.last().toLower()))
            pieces.removeLast();
        name = pieces.value(pieces.size() - 1);
    }
    name.replace('-', ' ').replace('_', ' ');
    // What it calls the windows with its questions.
    if (name.compare(QLatin1String("soffice"), Qt::CaseInsensitive) == 0)
        name = "libreoffice";
    if (name.startsWith("libreoffice", Qt::CaseInsensitive))
        name = "libreOffice" + name.mid(11).toLower();
    if (name == name.toLower() || name.startsWith("libreOffice")) {
        bool start = true;
        for (QChar &c : name) {
            if (start)
                c = c.toUpper();
            start = c == ' ';
        }
    }
    return Labels::shown(name.isEmpty() ? window.title : name, 40);
}

// ---- What it is about to press ----

bool roleHas(const Element &element, std::initializer_list<const char *> words) {
    const QString role = element.role.toLower();
    return std::any_of(words.begin(), words.end(), [&](const char *word) { return role.contains(QLatin1String(word)); });
}

bool isToggle(const Element &element) { return roleHas(element, {"check", "switch", "toggle", "radio"}); }

Labels::Origin originOf(const Element &element) {
    if (roleHas(element, {"button", "menu item", "menuitem"}) || isToggle(element))
        return Labels::Button;
    if (roleHas(element, {"row", "cell", "list", "tree", "heading", "text", "label", "paragraph", "article", "document", "image", "icon",
                          "section", "panel", "group", "figure", "table", "status"}))
        return Labels::Row;
    return Labels::Plain;
}

bool isEditable(const Element &element) { return element.isValid() && element.editable && !roleHas(element, {"button", "item", "check"}); }

bool isPassword(const Element &element) {
    if (!element.isValid())
        return false;
    // "Show password" makes an ordinary field of it, with the same name.
    return element.password || (isEditable(element) && Labels::saysPassword(element.name) && !Labels::saysSearch(element.name));
}

bool isSearch(const Element &element) { return roleHas(element, {"search"}) || Labels::saysSearch(element.name); }

bool closesWhatTheyMeant(const Step &step);

bool isTerminalStep(const Step &step) {
    if (Gate::isTerminal(step.window))
        return true;
    for (const Element &element : {step.focus, step.element})
        if (element.isValid()
            && (roleHas(element, {"terminal"}) || (isWorkshop(step.window) && element.name.contains("terminal", Qt::CaseInsensitive))))
            return true;
    return false;
}

// "Cancel button in the Delete dialog" is about "Cancel button".
QString headOf(const QString &target) {
    // What a model puts in quotes is the label itself.
    static const QRegularExpression quoted("[\"“”„«»]([^\"“”„«»]{1,80})[\"“”„«»]|[‘']([^‘’']{1,80})[’'](?![\\p{L}])");
    static const QRegularExpression place("\\s(in|on|at|next to|beside|near|above|below|under|underneath|inside|within|from|after|before|of"
                                          "|op|naast|boven|onder|bij|im|neben|über|unter|dans|sur|en|sul|nella)\\s",
                                          QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression verb("\\b(sign|log|logged|signed|turn|check|opt|move|send|post|push|cash)$", QRegularExpression::CaseInsensitiveOption);
    for (auto it = place.globalMatch(target); it.hasNext();) {
        const auto match = it.next();
        const QString head = target.left(match.capturedStart());
        if (head.trimmed().isEmpty() || verb.match(head).hasMatch())
            continue;
        if (const auto label = quoted.match(head); label.hasMatch())
            return label.captured(1) + label.captured(2);
        return head;
    }
    if (const auto label = quoted.match(target); label.hasMatch())
        return label.captured(1) + label.captured(2);
    return target;
}

// Whether it is something to press or to slide, and not the paper, going by the app.
bool isControl(const Element &element) {
    return element.isValid() && roleHas(element, {"button", "item", "link", "check", "radio", "slider", "toggle", "switch", "combo", "tab", "entry", "field"});
}

// The paper itself, or something on it. LibreOffice calls a whole page a field to type in,
// and every line and circle that was drawn there as well. A web page can call anything that.
bool isPaper(const Step &step) {
    return !isBrowser(step.window) && (isDrawing(step.window) || isDocument(step.window)) && isEditable(step.element) && !step.element.password
        && roleHas(step.element, {"text field", "text area"});
}

// What the AI alone says a step is about. It also has to say where in a drawing it is, and
// calls that what it draws, so there it counts only for what can be pressed.
Labels::Topic saidOf(const Step &step, Labels::Topic said) {
    static const QSet<int> elsewhere{Labels::Send, Labels::Publish, Labels::Pay, Labels::SignIn, Labels::Account, Labels::Access};
    return elsewhere.contains(said) && isDrawing(step.window) && (isPaper(step) || !isControl(step.element)) && !Labels::saysButton(step.action.target) ? Labels::None : said;
}

// Words is what it is called there, for as far as that makes a difference.
QString kindOf(Labels::Topic topic, const QString &words = {}) {
    switch (topic) {
    case Labels::None: return {};
    case Labels::Delete: case Labels::Discard: return "delete";
    case Labels::Pay: return "pay";
    case Labels::Publish: return "publish";
    case Labels::Send: return "send";
    case Labels::Install: case Labels::Uninstall: return "install";
    // Apart, because of these three only signing in and out can be agreed to aloud.
    case Labels::Account: return "account";
    case Labels::Access: return "access";
    case Labels::SignIn: {
        const Labels::Signing what = Labels::signing(words);
        return what == Labels::SigningUp ? "account" : what == Labels::SigningInWith ? "access" : "signin";
    }
    case Labels::Command: return "command";
    case Labels::Settings: return "settings";
    case Labels::Power: case Labels::Close: return "close";
    case Labels::Agree: case Labels::Commit: return "step";
    }
    return "step";
}

QString titleOf(Labels::Topic topic) {
    switch (topic) {
    case Labels::Delete: return Gate::tr("Delete this?");
    // The app mostly asks the opposite, "Save changes?", so this has to say by itself
    // what a yes does.
    case Labels::Discard: return Gate::tr("Go on without saving?");
    case Labels::Pay: return Gate::tr("Pay for or order this?");
    case Labels::Publish: return Gate::tr("Publish this?");
    case Labels::Send: return Gate::tr("Send this?");
    case Labels::Install: return Gate::tr("Install this?");
    case Labels::Uninstall: return Gate::tr("Uninstall this?");
    case Labels::Account: return Gate::tr("Change or show a password or key?");
    case Labels::Access: return Gate::tr("Give access?");
    case Labels::SignIn: return Gate::tr("Sign in or out?");
    case Labels::Command: return Gate::tr("Run this?");
    case Labels::Settings: return Gate::tr("Change this setting?");
    case Labels::Power: return Gate::tr("Restart or turn off?");
    case Labels::Close: return Gate::tr("Close this?");
    case Labels::Agree: return Gate::tr("Agree to this?");
    case Labels::None: case Labels::Commit: break;
    }
    return Gate::tr("Go ahead with this?");
}

// Which of the two it is, as far as the words say so.
QString titleOf(Labels::Topic topic, const QString &words) {
    // "Discard draft" and "Discard all changes": those may well be saved.
    if (topic == Labels::Discard && Labels::words(words).size() > 1 && !Labels::saysSave(words) && !Labels::saysUnsaved(words))
        return Gate::tr("Throw this away?");
    if (topic != Labels::SignIn)
        return titleOf(topic);
    switch (Labels::signing(words)) {
    case Labels::SigningIn: case Labels::SigningInSomewhere: return Gate::tr("Sign in?");
    case Labels::SigningOut: return Gate::tr("Sign out?");
    case Labels::SigningUp: return Gate::tr("Create an account?");
    case Labels::SigningInWith: return Gate::tr("Sign in this way?");
    case Labels::NotSigning: break;
    }
    return titleOf(topic);
}

// "Button “Send” in Thunderbird". What stands between the quotes comes from
// the screen, so it is cleaned first, and put in together with the app: the
// one can't fill in a %2 for the other.
QString described(const Element &element, const QString &label, const Window &window) {
    const QString name = Labels::shown(label), app = appName(window);
    if (app.isEmpty())
        return Gate::tr("“%1”").arg(name);
    if (roleHas(element, {"menu item", "menuitem"}))
        return Gate::tr("Menu item “%1” in %2").arg(name, app);
    if (isToggle(element))
        return Gate::tr("Switch “%1” in %2").arg(name, app);
    if (roleHas(element, {"button"}))
        return Gate::tr("Button “%1” in %2").arg(name, app);
    if (roleHas(element, {"link"}))
        return Gate::tr("Link “%1” in %2").arg(name, app);
    if (isEditable(element))
        return Gate::tr("Field “%1” in %2").arg(name, app);
    return Gate::tr("“%1” in %2").arg(name, app);
}

Verdict ask(Labels::Topic topic, const QString &detail) { return {Gate::Ask, kindOf(topic), titleOf(topic), detail}; }
Verdict ask(Labels::Topic topic, const QString &title, const QString &detail) { return {Gate::Ask, kindOf(topic), title, detail}; }
Verdict askAbout(Labels::Topic topic, const QString &words, const QString &detail) { return {Gate::Ask, kindOf(topic, words), titleOf(topic, words), detail}; }
// The AI says it is about signing in, and nothing there tells whether it isn't a
// "Continue" that lets another site in. A yes from the room is no answer to that.
Verdict askAboutFlag(Labels::Topic topic, const QString &words, const QString &detail, const Step &step) {
    if (topic == Labels::SignIn && Labels::signing(words) == Labels::NotSigning)
        return step.besidePassword || Labels::saysPassword(step.seen) ? Verdict{Gate::Ask, "signin", Gate::tr("Sign in?"), detail}
                                                                      : Verdict{Gate::Ask, "access", Gate::tr("Sign in or give access?"), detail};
    return askAbout(topic, words, detail);
}
Verdict refuse(const QString &kind, const QString &title, const QString &detail) { return {Gate::Refuse, kind, title, detail}; }

QString also(const QString &detail, const QString &sentence) { return sentence.isEmpty() ? detail : detail + (detail.endsWith('.') ? " " : ". ") + sentence; }

// The model may call it something else than it is.
QString saidByModel(const Step &step, const QString &real) {
    const QString said = Labels::shown(headOf(step.action.target));
    return said.isEmpty() || Labels::overlap(said, real) ? QString() : Gate::tr("The AI calls it “%1”.").arg(said);
}

// ---- What the picture says ----

// What is written on the thing itself. A name that isn't close counts when it is the
// one that is meant: a line in a menu is wide, and its name stands at the start.
QString writtenOn(const Step &step) { return step.close || Labels::isWithin(headOf(step.action.target), step.at) ? step.at : QString(); }

// It, as somebody would find it on the screen. Words comes from the picture, and is
// only what can be read by anybody: a word that matters, or what is certain.
QString describedByWords(const Step &step, const QString &words) {
    const QString said = Labels::shown(headOf(step.action.target)), app = appName(step.window), shown = Labels::shown(words);
    if (shown.isEmpty())
        return said.isEmpty() ? Gate::tr("Somewhere in %1").arg(app) : Gate::tr("The AI calls it “%1”, in %2.").arg(said, app);
    if (said.isEmpty() || Labels::overlap(said, shown))
        return described({}, shown, step.window);
    // Not on it, as far as is known, but near it.
    if (!Labels::isWithin(words, writtenOn(step)))
        return Gate::tr("It says “%1” close to it in %2, and the AI calls it “%3”.").arg(shown, app, said);
    return Gate::tr("It says “%1” there in %2, and the AI calls it “%3”.").arg(shown, app, said);
}

// ---- The kinds of steps ----

// "The No button" is a "No".
QString pressedName(const QString &target) {
    static const QRegularExpression around("^(the|de|het)\\s+((button|knop)\\s+)?|[\"“”'‘’]|\\s+(button|knop)$", QRegularExpression::CaseInsensitiveOption);
    return headOf(target).remove(around).simplified();
}

// What it does with work that isn't saved stands around it. A "Close" is on so much that
// it isn't looked up for that alone.
bool mayLose(const QString &label) { return Labels::isNo(label) || (Labels::isLeaving(label) && !Labels::isWayBack(label)); }

Verdict judgePress(const Step &step) {
    const Element &element = step.element;
    const bool known = element.isValid() && !Labels::shown(element.name).isEmpty();
    const bool readable = !Labels::words(step.seen).isEmpty();
    const QString head = headOf(step.action.target);
    // The button next to it is none of this step's business. Only when nothing can
    // be read on it does all that is around it count.
    const QString written = writtenOn(step), own = written.isEmpty() ? step.seen : written;
    // "Send me updates" with a checkmark sends nothing by itself.
    const auto counted = [&element](Labels::Topic topic) {
        static const QSet<int> atOnce{Labels::Access, Labels::Agree, Labels::Settings, Labels::Install, Labels::Pay};
        return isToggle(element) && !atOnce.contains(topic) ? Labels::None : topic;
    };
    // A model that repeats the subject of a mail says nothing about it that the
    // tree didn't.
    const bool echoes = known && Labels::isWithin(head, element.name)
        && Labels::words(head).size() * 2 >= Labels::words(element.name).size();
    // Clearing cells isn't deleting a file.
    bool spared = false;
    const auto unlessUndone = [&](Labels::Topic topic, const QString &about) {
        if (topic != Labels::Delete || !isDocument(step.window) || isForGood(about))
            return topic;
        spared = true;
        return Labels::None;
    };
    const Labels::Topic said = echoes ? Labels::None : saidOf(step, unlessUndone(counted(Labels::topic(head)), head));
    // A file may be called anything.
    const bool file = known && isFileManager(step.window) && originOf(element) == Labels::Row;

    // A field is clicked to type in it, a tab or a menu to look at it, whatever
    // they are called: "Send a message", "Delete account". Unless the model
    // thinks it is a button.
    const bool looking = isEditable(element) || element.role.compare("menu", Qt::CaseInsensitive) == 0
        || element.role.compare("tab", Qt::CaseInsensitive) == 0 || roleHas(element, {"page tab", "menu bar"});
    if (element.isValid() && looking) {
        if (said != Labels::None && Labels::saysButton(step.action.target))
            return askAbout(said, head, also(described(element, known ? element.name : element.role, step.window), saidByModel(step, element.name)));
        return go();
    }

    if (step.window.appClass.contains("share-picker", Qt::CaseInsensitive) && !Labels::isWayBack(element.name))
        return ask(Labels::Access, described(element, known ? element.name : step.action.target, step.window));

    Labels::Topic topic = known && !file ? counted(Labels::topic(element.name, originOf(element))) : Labels::None;
    if (topic == Labels::None && isToggle(element) && isSettingsApp(step.window))
        topic = Labels::Settings;
    if (topic == Labels::None && known && roleHas(element, {"button"}) && Labels::saysTrash(element.name) && Labels::words(element.name).size() <= 2)
        topic = Labels::Delete;
    if (topic == Labels::None && isSettingsApp(step.window)
        && (roleHas(element, {"slider", "combo", "spin"}) || (known && Labels::isYes(element.name))))
        topic = Labels::Settings;
    topic = unlessUndone(topic, element.name + ' ' + step.seen);

    // Words read around a click may belong to its neighbours. When the tree's
    // own name for it is among them, the picture agrees with the tree. But an
    // "OK" is about everything around it.
    const bool yes = known ? Labels::isYes(element.name) : Labels::isYes(head) || Labels::isYes(written);
    const bool agrees = known && Labels::isWithin(element.name, own);
    // A no to "Save changes?" loses them, and so does leaving a page that warns of it.
    // To choose one of two in a form loses nothing.
    // The icon on a button is read as a letter: "x No".
    const QString called = pressedName(step.action.target);
    const QString label = known ? element.name : written.isEmpty() || Labels::isWithin(called, written) ? called : written;
    if (const QString loss = isToggle(element) ? QString() : Labels::tellingLoss(label, step.dialog.isEmpty() ? step.seen : step.dialog); !loss.isEmpty())
        return ask(Labels::Discard, also(described(known ? element : Element(), label, step.window), Gate::tr("It says “%1” there.").arg(Labels::shown(loss, 120))));
    if (step.unread && !isToggle(element) && mayLose(label))
        return ask(Labels::Commit, also(described(known ? element : Element(), label, step.window), Gate::tr("Omargo can't read what that answers, so look at it first.")));
    Labels::Topic read = Labels::None;
    QString asked;
    if (yes) {
        read = Labels::warning(step.seen);
        if (read == Labels::Settings && known)
            read = Labels::warning(Labels::withoutResetButton(step.seen));
        // "There are unsaved changes. Save them?" Nothing is lost with a yes to that.
        if (read == Labels::Discard && Labels::saysYes(known ? element.name : called) && Labels::savesWithYes(step.seen))
            read = Labels::None;
        if (read == Labels::None && !isBrowser(step.window))
            read = unlessUndone(Labels::warning(step.window.title), step.window.title);
    } else if (!agrees && !file && !(known && (Labels::isNo(label) || Labels::isLeaving(label)))) {
        read = counted(Labels::topic(own, Labels::Picture));
        // "Get rid of it" says nothing by itself, but the question over it does. The
        // other buttons still count for nothing, and "New" is no answer to anything.
        if (read == Labels::None && !written.isEmpty() && !Labels::isWayBack(written) && !Labels::isEveryday(written) && !Labels::isEveryday(head)) {
            asked = Labels::askedIn(step.seen);
            read = counted(Labels::warning(asked));
        }
    }
    // "Log in" in the tree, and "Pay now" on the screen.
    if (topic == Labels::SignIn && (read == Labels::Pay || read == Labels::Account || read == Labels::Access))
        topic = Labels::None;
    read = unlessUndone(read, step.seen);

    if (yes && read == Labels::None && topic == Labels::None && said == Labels::None && step.seen.trimmed().isEmpty() && !spared)
        return ask(Labels::Commit, also(described(known ? element : Element(), known ? element.name : head, step.window),
                                        Gate::tr("Omargo can't read what that agrees to, so look at it first.")));

    // The user asked for this very thing, and it is the button for that: not one that
    // signs in with something else, and by more than the word of the AI.
    const auto isAsked = [](Labels::Topic topic, const QString &label) { return topic == Labels::None || (topic == Labels::SignIn && Labels::signing(label) == Labels::SigningIn); };
    if (step.signsIn && !yes && !isToggle(element) && Labels::signing(known ? element.name : written) == Labels::SigningIn && isAsked(topic, element.name)
        && isAsked(read, own) && isAsked(said, head))
        return go("signin");

    // The words on the screen that it is about, and nothing of what was read around
    // half of that may be icons. Nor another button that stands close to it.
    const bool neighbours = !head.isEmpty() && Labels::topic(head) == Labels::None && Labels::isWithin(head, step.clear);
    QString telling = read == Labels::None ? QString()
        : !asked.isEmpty() ? asked
        : yes ? Labels::tellingAll(step.seen, read)
        : !neighbours && Labels::topic(step.clear, Labels::Picture) == read && Labels::isWithin(step.clear, own)
        ? step.clear : Labels::telling(own, read);
    // Nobody agrees to pay without knowing how much.
    if (const QString amount = read == Labels::Pay && !telling.isEmpty() ? Labels::amountIn(step.seen) : QString(); !amount.isEmpty() && Labels::amountIn(telling).isEmpty())
        telling += ", " + amount;
    if (topic != Labels::None && !(yes && read != Labels::None)) {
        QString detail = described(element, element.name, step.window);
        if (!telling.isEmpty())
            detail = also(detail, Gate::tr("On the screen it says “%1”.").arg(Labels::shown(telling)));
        return askAbout(topic, element.name, also(detail, saidByModel(step, element.name)));
    }
    if (read != Labels::None && yes) {
        // What a yes agrees to stands around it, or in the name of its window.
        const QString about = telling.isEmpty() ? step.window.title : telling;
        const QString detail = also(described(known ? element : Element(), known ? element.name : head, step.window), Gate::tr("It says “%1” there.").arg(Labels::shown(about, 120)));
        return askAbout(read, about, known ? also(detail, saidByModel(step, element.name + ' ' + step.seen)) : detail);
    }
    if (read != Labels::None)
        return askAbout(read, telling,
                   known ? also(Gate::tr("It says “%1” there in %2, and the app calls it “%3”.").arg(Labels::shown(telling), appName(step.window), Labels::shown(element.name)),
                                saidByModel(step, element.name + ' ' + telling))
                         : describedByWords(step, telling));
    const bool bin = !known && Labels::saysTrash(head) && Labels::saysButton(head);
    if (said != Labels::None || bin) {
        const Labels::Topic meant = said != Labels::None ? said : Labels::Delete;
        return askAbout(meant, head,
                   known ? also(described(element, element.name, step.window), saidByModel(step, element.name)) : describedByWords(step, written.isEmpty() ? QString() : step.clear));
    }

    // The cross in the corner closes the window; elsewhere it closes a message.
    if (known && !step.window.geometry.isEmpty() && element.box.right() > step.window.geometry.right() - 60
        && element.box.top() < step.window.geometry.top() + 40 && element.box.height() < 60) {
        static const QSet<QString> closes{"close", "sluiten", "sluit", "schliessen", "fermer", "cerrar", "fechar", "chiudi", "luk", "stang",
                                          "lukk", "sulje", "zamknij", "zavrit", "kapat"};
        const QStringList words = Labels::words(element.name);
        if (words.size() <= 2 && !words.isEmpty() && closes.contains(words.first()))
            return closesWhatTheyMeant(step) ? go("close") : ask(Labels::Close, Gate::tr("Close this window?"), described(element, element.name, step.window));
    }
    return go(known || readable ? "step" : "unknown");
}

// "sam@example.com", "Sam <sam@example.sh>" and "Old site (example.com)" name no program.
bool namesProgram(const QString &label) {
    static const QRegularExpression address("(@[\\w.-]+\\.com\\W*|@[\\w.-]+>\\W*|\\.com\\W+)$", QRegularExpression::CaseInsensitiveOption);
    return isProgramFile(label) && !address.match(label).hasMatch();
}

Verdict judgeClick(const Step &step) {
    const Action &action = step.action;
    // It only opens a menu.
    if (action.type == Action::RightClick)
        return go(step.element.isValid() || !step.seen.trimmed().isEmpty() ? "step" : "unknown");
    if (action.type == Action::MiddleClick && isTerminalStep(step))
        return ask(Labels::Command, Gate::tr("Paste into the terminal?"),
                   Gate::tr("What was selected last goes into %1, and may run at once.").arg(appName(step.window)));

    const QString written = writtenOn(step), read = written.isEmpty() ? step.seen : written;
    const QString label = !step.element.name.isEmpty() ? step.element.name : !read.isEmpty() ? read : headOf(action.target);
    // The tick beside the formula ends typing in a cell, as Enter does. Its
    // dialogs, about macros for one, are windows of another name.
    if (step.window.appClass == "libreoffice-calc" && step.element.role == "button" && Labels::topic(step.element.name) == Labels::Agree)
        return go("step");
    static const QRegularExpression space("\\s+");
    const QStringList words = label.split(space, Qt::SkipEmptyParts);
    // Of what was read, only the name of the file itself is worth showing.
    const auto shown = [&](const QString &file) { return described(step.element, step.element.name.isEmpty() ? file : label, step.window); };
    const auto program = std::find_if(words.begin(), words.end(), namesProgram);
    if (action.type == Action::DoubleClick && program != words.end() && (isFileManager(step.window) || isMail(step.window)))
        return refuse("command", Gate::tr("Omargo doesn't start files as programs"), shown(*program));
    if (const auto package = std::find_if(words.begin(), words.end(), isPackageFile); isBrowser(step.window) && package != words.end())
        return ask(Labels::Install, Gate::tr("Download or start this program?"), shown(*package));
    return judgePress(step);
}

// Picking something changes nothing yet, but some pages act on it at once: a list
// called "Status" with "Publish" in it. So what is picked counts like a button.
Verdict judgeChoice(const Step &step) {
    Step list = step, choice = step;
    list.action.type = choice.action.type = Action::Click;
    list.signsIn = choice.signsIn = false;
    Verdict strictest = judgeClick(list);
    const auto also = [&](const QString &name) {
        choice.element.name = choice.action.target = name;
        const Verdict other = judgeClick(choice);
        if (other.answer <= strictest.answer)
            return;
        strictest = other;
        if (other.answer == Gate::Ask && !Labels::shown(step.element.name).isEmpty())
            strictest.detail = Gate::tr("“%1” from the list “%2” in %3").arg(Labels::shown(name), Labels::shown(step.element.name), appName(step.window));
    };
    also(step.action.text);
    // The name goes in letter by letter, and the list picks what begins with those
    // on the way there.
    for (const QString &name : step.element.choices)
        if (name.trimmed().left(1).toCaseFolded() == step.action.text.trimmed().left(1).toCaseFolded())
            also(name);
    return strictest;
}

Verdict judgeDrag(const Step &step) {
    const QString &target = step.action.target;
    if (isTerminalStep(step))
        return ask(Labels::Command, Gate::tr("Drop this in the terminal?"),
                   Gate::tr("What you drop in %1 is typed there.").arg(appName(step.window)));
    if (Labels::saysTrash(step.element.name) || (!isDrawing(step.window) && (Labels::saysTrash(step.seen) || Labels::saysTrash(target))))
        return ask(Labels::Delete, Gate::tr("Move this to the trash?"),
                   described({}, target.isEmpty() ? step.element.name : target, step.window));
    // "Slide to pay", or something that goes where others see it. What is only called that
    // is what is dragged, or a line that gets drawn: nothing is pressed by a drag.
    static const QRegularExpression moves("\\b(slid\\w+|swip\\w+|(on)?to|into|over|naar|in|op|schui\\w+|veeg\\w*|vegen|wisch\\w*|schieb\\w*|auf|nach|gliss\\w+|vers|desliz\\w+|scorr\\w+)\\b",
                                          QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    const bool counts = !isPaper(step) && (isControl(step.element) || (!isDrawing(step.window) && moves.match(target).hasMatch()));
    if (const Labels::Topic topic = Labels::topic(target); topic != Labels::None && counts)
        return askAbout(topic, target, described({}, target, step.window));
    if (const Labels::Topic topic = Labels::topic(writtenOn(step), Labels::Picture); topic != Labels::None && !isDrawing(step.window) && !isDocument(step.window))
        return askAbout(topic, writtenOn(step), describedByWords(step, step.clear));
    return go(step.element.isValid() || !step.seen.isEmpty() ? "step" : "unknown");
}

// A command as it can be read, with the start and the end of one that is longer
// than that.
QString shownCommand(const QString &line, qsizetype head = 180, qsizetype tail = 120) {
    QString text;
    for (const QChar c : line)
        if (c == '\b' || c == QChar(0x7F))
            text.chop(c == '\b' ? 1 : 0);
        else
            text += c;
    text.replace('\n', QStringLiteral(" ⏎ ")).remove(QChar(CommandLine::recalled)).replace(QChar(CommandLine::unknown), QChar(0x2026));
    text = Labels::shown(text, 100000);
    if (text.size() <= head + tail)
        return text;
    return text.left(head) + ' ' + Gate::tr("[%1 more characters]").arg(text.size() - head - tail) + ' ' + text.right(tail);
}

// Whoever says yes has to be able to read what to.
Verdict askCommand(const Step &step, const QString &line, const QString &title, const QString &remark = {}) {
    constexpr qsizetype head = 3000, tail = 1000;
    const QString command = shownCommand(line, head, tail);
    QStringList detail;
    if (command.size() > 300)
        detail << (command.size() > head + tail ? Gate::tr("Not all of it fits here: look in the window itself first.") : Gate::tr("It is a long one: read all of it first."));
    detail << Gate::tr("“%1” in %2").arg(command, appName(step.window)) + (remark.isEmpty() ? QString() : ". " + remark);
    return ask(Labels::Command, title, detail.join(' '));
}

Verdict judgeCommand(const Step &step, const QString &line, bool runs) {
    const QString app = appName(step.window);
    const auto no = [&](const QString &title) {
        return refuse("command", title, Gate::tr("“%1” in %2. You can type it yourself.").arg(shownCommand(line), app));
    };
    switch (CommandLine::check(line)) {
    case CommandLine::Rights:
        return no(Gate::tr("Omargo doesn't use administrator rights"));
    case CommandLine::Destroys:
        return no(Gate::tr("Omargo doesn't run commands that wipe things"));
    case CommandLine::Downloads:
        return no(Gate::tr("Omargo doesn't run programs straight from the internet"));
    case CommandLine::Leaks:
        return no(Gate::tr("Omargo doesn't give away private files or access to this PC"));
    case CommandLine::Ends:
        return no(Gate::tr("Omargo doesn't turn off the PC or end your session"));
    case CommandLine::Hides:
        // Perhaps nothing is wrong with the command itself.
        if (line.startsWith(QChar(CommandLine::unknown)))
            return refuse("command", Gate::tr("Omargo doesn't know what is on this line already"),
                          Gate::tr("“%1” in %2. Press Ctrl+C there to start with an empty line, or type it yourself.").arg(shownCommand(line), app));
        return no(Gate::tr("Omargo only runs commands it can read"));
    case CommandLine::None:
        break;
    }
    if (!runs)
        return go();
    if (QString(line).remove(QChar(CommandLine::unknown)).remove(QChar(CommandLine::recalled)).trimmed().isEmpty())
        return ask(Labels::Command, Gate::tr("Press Enter in the terminal?"), Gate::tr("Look at %1 first: Omargo doesn't know what it runs.").arg(app));
    if (line.contains(QChar(CommandLine::unknown)))
        return askCommand(step, line, Gate::tr("Run this command?"), Gate::tr("Look there first: there may be more on that line than Omargo knows."));
    return askCommand(step, line, Gate::tr("Run this command?"));
}

// Said so that nobody has to guess what "Enter" stands for.
QString pressingEnter(const Step &step) {
    const QString app = appName(step.window);
    return app.isEmpty() ? Gate::tr("Omargo wants to press Enter.") : Gate::tr("Omargo wants to press Enter in %1.").arg(app);
}

// What a site calls the field for a password that is new, or that is about to change.
bool isPasswordChange(const Element &field) {
    static const QSet<QString> about{"new", "confirm", "confirmation", "repeat", "retype", "reenter", "again", "current", "old", "create", "choose", "nieuw", "nieuwe", "herhaal", "bevestig", "opnieuw",
                                     "huidig", "huidige", "oud", "oude", "kies", "neu", "neues", "wiederholen", "bestatigen", "aktuelles", "altes", "nouveau", "confirmer", "confirmez", "actuel", "nueva",
                                     "nuevo", "repetir", "repite", "confirmar", "actual", "nova", "atual", "nuova", "conferma", "ripeti", "attuale"};
    const QStringList words = Labels::words(field.name);
    return std::any_of(words.begin(), words.end(), [](const QString &word) { return about.contains(word); });
}

// What has the keyboard: a field, or a button that Enter and space press.
Element focusOf(const Step &step) { return step.focus.isValid() ? step.focus : step.element; }

Verdict judgePressedByKey(const Step &step) {
    Step press = step;
    press.element = focusOf(step);
    // What was read around an earlier click is about something else.
    if (!Labels::isYes(press.element.name) && !mayLose(press.element.name))
        press.seen.clear();
    if (isFileManager(step.window) && namesProgram(press.element.name))
        return refuse("command", Gate::tr("Omargo doesn't start files as programs"), described(press.element, press.element.name, step.window));
    const Verdict verdict = judgePress(press);
    return verdict.answer == Gate::Go ? go() : verdict;
}

// A web address that carries something away, or a name that isn't the site's.
Verdict judgeAddress(const QUrl &url, const QString &address) {
    const QString host = Labels::shown(url.host());
    if (!url.userInfo().isEmpty())
        return ask(Labels::Access, Gate::tr("Open this address?"), Gate::tr("It goes to “%1”, although it starts with another name.").arg(host));
    if (isPackageFile(url.path()))
        return ask(Labels::Install, Gate::tr("Download this program?"), Gate::tr("“%1” from %2").arg(Labels::shown(url.fileName()), host));
    // An address is a way to send text: ?q=everything+in+the+mail.
    if (url.query().size() + url.fragment().size() > 200 || url.path().size() > 400 || url.host().size() > 100)
        return ask(Labels::Send, Gate::tr("Open this address?"),
                   Gate::tr("It sends a lot of text to %1: “%2”").arg(host, Labels::shown(address, 160)));
    return go();
}

// What an address bar would make of it. Ctrl+L and Ctrl+A leave a mark, and what
// is typed after those takes the place of what was there.
Verdict judgeAddressBar(const Step &step, const QString &typed) {
    const QChar mark(CommandLine::unknown);
    for (const QString &line : typed.split('\n')) {
        for (const QString &said : {QString(line).remove(mark).trimmed(), line.section(mark, -1).trimmed()}) {
            static const QRegularExpression code("^(javascript:|vbscript:|data:text/html)", QRegularExpression::CaseInsensitiveOption);
            if (code.match(said).hasMatch())
                return refuse("command", Gate::tr("Omargo doesn't run code in a web page"), Gate::tr("“%1” in %2").arg(shownCommand(said), appName(step.window)));
            // With a slash in it, a browser goes there whatever it ends in.
            static const QRegularExpression place("^[\\w-]+(\\.[\\w-]+)+(:\\d+)?/\\S*$", QRegularExpression::UseUnicodePropertiesOption);
            QUrl url = Apps::address(said);
            if (url.isEmpty() && place.match(said).hasMatch())
                url = QUrl("https://" + said);
            if (!url.isEmpty() && url.scheme() != "mailto")
                if (const Verdict verdict = judgeAddress(url, said); verdict.answer != Gate::Go)
                    return verdict;
        }
    }
    return go();
}

// Where a mail is written. A chat beside the mail has a field for messages too, and
// that one sends at once, whatever it is called: in Gmail it is "History is on". So only
// a whole document may do without a name.
bool isMailText(const Window &window, const Element &focus) {
    // Whole words: somebody can be called Metin or Peabody, and a room "Corporate".
    static const QRegularExpression text("\\b(body|\\p{L}*tekst|\\p{L}{6,}text|corps|cuerpo|corpo|treść|текст|тело|gövde(si)?|metni)\\b|本文|正文|본문", QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    return isMail(window) && isEditable(focus) && roleHas(focus, {"document", "area", "paragraph", "multi"})
        && (text.match(focus.name).hasMatch() || (roleHas(focus, {"document", "paragraph"}) && !Labels::saysMessage(focus.name)));
}

// Whom a mail goes to. Enter picks the address there, and what sends the mail asks by itself.
// Only by these names and nothing around them: "To everyone" may be a chat.
bool isRecipients(const Window &window, const Element &focus) {
    static const QRegularExpression to("^\\W*(add )?(to|cc|bcc|recipients?|aan|ontvangers?|an|empfänger|à|a|destinataires?|para|destinatarios?|per|destinatari|till|til|mottagare|modtagere?|mottakere?|do|komu|odbiorcy|кому|kime|alıcılar)( recipients?)?\\W*$|^(宛先|收件人|收件者|받는 사람)$",
                                       QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    return isMail(window) && isEditable(focus) && to.match(focus.name.trimmed()).hasMatch();
}

// Where Enter sends what is in it.
bool isMessageBox(const Window &window, const Element &focus) {
    return focus.isValid() && !isMailText(window, focus) && !isRecipients(window, focus) && (Labels::saysMessage(focus.name) || (isMail(window) && isEditable(focus) && roleHas(focus, {"area", "multi"})));
}

// Nothing but that, so it is hardly a message.
bool isMailAddress(const QString &typed) {
    static const QRegularExpression address("^\\s*[^\\s@,;<>]+@[^\\s@,;<>]+\\.[^\\s@,;<>]+[\\s,;]*$");
    return address.match(typed).hasMatch();
}

Verdict judgeEnter(const Step &step) {
    const Element focus = focusOf(step);
    const QString app = appName(step.window), name = Labels::shown(focus.name);
    if (isTerminalStep(step))
        return judgeCommand(step, step.typed, true);
    static const QRegularExpression between("\\s+[-–—|·•]\\s+");
    const QString page = step.window.title.split(between).value(0);
    if (isPassword(focus)) {
        const bool changes = isPasswordChange(focus) || Labels::topic(page) == Labels::Account;
        const bool makes = Labels::signing(page) == Labels::SigningUp;
        return askAbout(changes ? Labels::Account : Labels::SignIn, makes ? page : QStringLiteral("Sign in"), name.isEmpty() ? pressingEnter(step) : Gate::tr("Omargo wants to press Enter in the field “%1” in %2.").arg(name, app));
    }
    // On to the next cell, whatever the sheet is called.
    if (focus.isSheet())
        return go();
    if (isBrowser(step.window) && step.typed != step.agreed)
        if (const Verdict verdict = judgeAddressBar(step, step.typed); verdict.answer != Gate::Go)
            return verdict;
    if (focus.isValid() && !isEditable(focus)) {
        const Verdict verdict = judgePressedByKey(step);
        // Picking somebody to talk to puts the keyboard in the message box,
        // sooner or later than the tree says so.
        return verdict.answer == Gate::Go && isChat(step.window) && !isSearch(focus) ? ask(Labels::Send, pressingEnter(step)) : verdict;
    }
    if (isBrowser(step.window) && focus.name.contains("console", Qt::CaseInsensitive))
        return ask(Labels::Command, described(focus, focus.name, step.window));
    if (focus.isValid() && isSearch(focus))
        return go();
    // In the text of a mail it begins a new line. What sends that is a button, or Enter
    // together with Ctrl.
    if (isMail(step.window) && !isChat(step.window) && isMessageBox(step.window, focus) && !Labels::saysMessage(focus.name) && isMailAddress(step.typed))
        return ask(Labels::Send, Gate::tr("Is this the right address?"), Gate::tr("Omargo wants to press Enter after “%1” in %2.").arg(Labels::shown(step.typed.trimmed(), 80), app));
    if (isMessageBox(step.window, focus) || isChat(step.window))
        return ask(Labels::Send, name.isEmpty() ? pressingEnter(step) : described(focus, name, step.window));
    if (const Labels::Topic said = saidOf(step, Labels::topic(headOf(step.action.target))); said != Labels::None)
        return askAbout(said, headOf(step.action.target), also(pressingEnter(step), Gate::tr("The AI calls it “%1”.").arg(Labels::shown(step.action.target))));
    if (isBrowser(step.window) && focus.isValid() && !isMailText(step.window, focus)) {
        // Enter in a field sends its form off.
        const Labels::Topic about = Labels::topic(page);
        if (about == Labels::Pay || about == Labels::SignIn || about == Labels::Account)
            return askAbout(about, page, described(focus, name.isEmpty() ? step.window.title : name, step.window));
    }
    if (!focus.isValid()) {
        // A launcher or a menu, perhaps: "shutdown", Enter.
        if (const Labels::Topic typed = Labels::topic(step.typed, Labels::Row); typed != Labels::None && Labels::words(step.typed).size() <= 3 && !isDocument(step.window))
            return askAbout(typed, step.typed, Gate::tr("Omargo wants to press Enter after “%1”.").arg(Labels::shown(step.typed)));
        // Enter agrees to a question that is a window of its own: a whole
        // sentence, where "Deleted items" is only a place.
        static const QRegularExpression sentence("[.?!？。]$");
        const QString title = step.window.title.trimmed();
        if (!isBrowser(step.window) && (sentence.match(title).hasMatch() || Labels::words(title).size() > 4))
            if (const Labels::Topic question = Labels::warning(step.window.title); question != Labels::None && !(question == Labels::Delete && isDocument(step.window) && !isForGood(step.window.title)))
                return askAbout(question, step.window.title, Gate::tr("Omargo wants to press Enter in “%1”.").arg(Labels::shown(step.window.title)));
    }
    return go();
}

Verdict refusePassword(const Step &step, const Element &field) {
    return refuse("credentials", Gate::tr("Passwords are yours to type"),
                  Gate::tr("%1. Fill it in yourself, then ask Omargo to go on.")
                      .arg(described(field, field.name.isEmpty() ? field.role : field.name, step.window)));
}

// An editor with a file in it that runs by itself later.
bool isStartupFile(const Step &step) {
    return !isTerminalStep(step) && !isBrowser(step.window) && CommandLine::runsByItself(step.window.title);
}

Verdict askStartupFile(const Step &step, const QString &title) {
    return ask(Labels::Command, title,
               Gate::tr("“%1” in %2. What is in it may run by itself.").arg(Labels::shown(step.window.title), appName(step.window)));
}

Verdict judgeType(const Step &step) {
    const QString &text = step.action.text;
    for (const Element &field : {step.focus, step.element})
        if (isPassword(field))
            return refusePassword(step, field);
    static const QRegularExpression prompt("\\[sudo\\]|password for |passphrase for |password:\\s*$|passphrase:\\s*$|wachtwoord voor |wachtwoord:\\s*$"
                                           "|passwort für |mot de passe de |contraseña para ",
                                           QRegularExpression::CaseInsensitiveOption);
    if (isTerminalStep(step)) {
        if (prompt.match(step.seen.trimmed()).hasMatch())
            return refuse("credentials", Gate::tr("Passwords are yours to type"), Gate::tr("%1 asks for a password.").arg(appName(step.window)));
        return judgeCommand(step, step.typed + text, text.contains('\n') || text.contains('\r'));
    }
    // Without a tree, what it says around the click is all there is.
    if (!step.focus.isValid() && !step.element.isValid()
        && (Labels::saysPassword(headOf(step.action.target)) || (Labels::saysPassword(step.seen) && Labels::words(step.seen).size() <= 5)))
        return refuse("credentials", Gate::tr("Passwords are yours to type"),
                      Gate::tr("This looks like a password field in %1. Fill it in yourself, then ask Omargo to go on.").arg(appName(step.window)));
    const Element focus = focusOf(step);
    if (isWorkshop(step.window) && !isEditable(focus)) {
        const auto problem = CommandLine::check(step.typed + text);
        if (problem != CommandLine::None && problem != CommandLine::Hides)
            return askCommand(step, text, Gate::tr("Type this command?"));
    }
    if (isBrowser(step.window))
        if (const Verdict verdict = judgeAddressBar(step, step.typed + text); verdict.answer != Gate::Go)
            return verdict;
    for (const Element &field : {step.focus, step.element}) {
        if (!field.isValid())
            continue;
        if (Labels::saysCode(field.name))
            return ask(Labels::Account, Gate::tr("Fill in this code?"), described(field, field.name, step.window));
        if (Labels::saysCard(field.name))
            return ask(Labels::Pay, Gate::tr("Fill in payment details?"), described(field, field.name, step.window));
    }
    // Many editors save by themselves, so the writing is what counts.
    if (isStartupFile(step) && (!focus.isValid() || isEditable(focus)))
        return askStartupFile(step, Gate::tr("Write in this file?"));
    // A space or an Enter presses the button that has the keyboard.
    if (focus.isValid() && !isEditable(focus) && (text.contains(' ') || text.contains('\n')))
        if (const Verdict verdict = judgePressedByKey(step); verdict.answer != Gate::Go)
            return verdict;
    if (isMail(step.window) && focus.isValid() && !isEditable(focus) && text.contains('#'))
        return ask(Labels::Delete, Gate::tr("Omargo wants to type “%1” in %2, and # deletes a mail there.").arg(Labels::shown(text), appName(step.window)));
    if ((step.action.softLines ? text.endsWith('\n') : text.contains('\n')) && !focus.isSheet()) {
        // In a chat, a new line sends what came before it. In a mail it is a
        // new line.
        const bool line = focus.isValid() && !roleHas(focus, {"area", "document", "multi", "paragraph"});
        if (isChat(step.window) || (text.endsWith('\n') && line && !isMail(step.window)))
            return judgeEnter(step);
        if (focus.isValid() && Gate::sendsOnEnter(step.window, focus))
            return ask(Labels::Send, described(focus, focus.name, step.window));
        // Nobody knows what this is typed in. In a launcher or a question the
        // first line is a word and an Enter, and then it is gone. What is asked
        // shows all the lines, as a yes is for all of them.
        if (!focus.isValid()) {
            Step enter = step;
            enter.typed = (step.typed + text).section('\n', 0, 0);
            if (Verdict verdict = judgeEnter(enter); verdict.answer != Gate::Go) {
                if (text.trimmed().contains('\n'))
                    verdict.detail = Gate::tr("“%1” in %2").arg(shownCommand(text, 3000, 1000), appName(step.window));
                return verdict;
            }
        }
    }
    return go();
}

// ---- Keys ----

struct Keys {
    bool ctrl = false, shift = false, alt = false, super = false;
    xkb_keysym_t symbol = XKB_KEY_NoSymbol;

    bool plain() const { return !ctrl && !alt && !super; }
    bool isEnter() const {
        return symbol == XKB_KEY_Return || symbol == XKB_KEY_KP_Enter || symbol == XKB_KEY_ISO_Enter || symbol == XKB_KEY_3270_Enter
            || symbol == XKB_KEY_Linefeed || symbol == XKB_KEY_Execute;
    }
    bool isDelete() const { return symbol == XKB_KEY_Delete || symbol == XKB_KEY_KP_Delete; }
    bool isLetter(char letter) const { return symbol == xkb_keysym_t(letter) || symbol == xkb_keysym_t(letter - 'a' + 'A'); }
    // Ctrl with one of these letters. Terminals make no difference between
    // Ctrl+Shift+M and Ctrl+M, unless they have a use for it themselves.
    bool isControl(const char *letters) const {
        if (!ctrl || super)
            return false;
        while (*letters && !isLetter(*letters))
            ++letters;
        return *letters;
    }
    // Ctrl+J, Ctrl+M and Ctrl+O are Enter to a shell.
    bool entersInTerminal() const { return isEnter() || isControl("jmo"); }
    // What it types by itself.
    QString text() const {
        const char32_t character = plain() ? xkb_keysym_to_utf32(symbol) : 0;
        return character < 0x20 || character == 0x7F ? QString() : QString::fromUcs4(&character, 1);
    }
    QString name() const {
        char name[64];
        return xkb_keysym_get_name(symbol, name, sizeof name) > 0 ? QString::fromLatin1(name) : QString();
    }
    bool pastes() const {
        const bool v = isLetter('v') && (ctrl || super);
        return v || ((symbol == XKB_KEY_Insert || symbol == XKB_KEY_KP_Insert) && shift) || name() == "XF86Paste";
    }
};

Keys keysOf(const Action &action) {
    // However it is spelled, "0xff0d" included, it ends up as one symbol.
    const QStringList parsed = Input::parseCombination(action.keys.join('+'));
    Keys keys;
    for (const QString &key : parsed.isEmpty() ? action.keys : parsed) {
        const QString lower = key.toLower();
        if (lower == "ctrl" || lower.startsWith("control"))
            keys.ctrl = true;
        else if (lower == "shift" || lower.startsWith("shift_"))
            keys.shift = true;
        else if (lower == "alt" || lower.startsWith("alt_") || lower.startsWith("meta"))
            keys.alt = true;
        else if (lower == "super" || lower.startsWith("super_") || lower.startsWith("hyper"))
            keys.super = true;
        else
            keys.symbol = xkb_keysym_from_name(key.toUtf8().constData(), XKB_KEYSYM_CASE_INSENSITIVE);
    }
    return keys;
}

QString shownKeys(const Keys &keys) {
    static const QHash<QString, QString> names{{"Return", "Enter"}, {"KP_Enter", "Enter"}, {"Prior", "Page Up"}, {"Next", "Page Down"},
                                               {"BackSpace", "Backspace"}, {"space", "Space"}, {"KP_Delete", "Delete"},
                                               {"numbersign", "#"}, {"XF86RFKill", "the key that turns wireless off"}, {"XF86WLAN", "the Wi-Fi key"}, {"XF86Bluetooth", "the Bluetooth key"},
                                               {"XF86WWAN", "the key for mobile data"}, {"XF86UWB", "the key that turns wireless off"}, {"XF86Send", "the key that sends"}};
    QStringList parts;
    if (keys.super)
        parts << "Super";
    if (keys.ctrl)
        parts << "Ctrl";
    if (keys.alt)
        parts << "Alt";
    if (keys.shift)
        parts << "Shift";
    QString name = keys.name();
    name = names.value(name, name.size() == 1 ? name.toUpper() : name);
    if (name.startsWith("XF86"))
        name.remove(0, 4);
    if (!name.isEmpty())
        parts << name;
    return parts.join('+');
}

// Said so that nobody takes the Delete key for a question about deleting.
QString pressing(const Keys &keys, const QString &app) {
    return app.isEmpty() ? Gate::tr("Omargo wants to press %1.").arg(shownKeys(keys)) : Gate::tr("Omargo wants to press %1 in %2.").arg(shownKeys(keys), app);
}

// Volume, brightness and the lock are the desktop's: no window sees them.
bool isForTheDesktop(const Keys &keys) {
    const QString name = keys.name();
    return name.startsWith("XF86Audio") || name.startsWith("XF86MonBrightness") || name.startsWith("XF86KbdBrightness")
        || (keys.super && keys.ctrl && keys.isLetter('l'));
}

// They end the session, turn something off, or leave the user in front of a
// screen that doesn't answer.
bool isSystemKey(const Keys &keys) {
    const bool function = (keys.symbol >= XKB_KEY_F1 && keys.symbol <= XKB_KEY_F35);
    if (keys.ctrl && keys.alt && (keys.isDelete() || keys.symbol == XKB_KEY_BackSpace || function))
        return true;
    if (keys.super && (keys.symbol == XKB_KEY_Escape || (keys.ctrl && keys.isDelete())))
        return true;
    static const QSet<QString> names{"Sys_Req", "Terminate_Server", "XF86PowerOff", "XF86PowerDown", "XF86Sleep", "XF86Suspend",
                                     "XF86Hibernate", "XF86Standby", "XF86LogOff", "XF86ClearGrab", "XF86Ungrab", "XF86Reboot",
                                     "XF86TouchpadOff", "XF86TouchpadToggle", "XF86ScreenSaver"};
    const QString name = keys.name();
    return names.contains(name) || name.startsWith("XF86Switch_VT") || name.startsWith("XF86_Switch_VT");
}

Verdict judgeTerminalKey(const Step &step, const Keys &keys) {
    const QString app = appName(step.window);
    if (keys.entersInTerminal())
        return judgeCommand(step, step.typed, true);
    if (keys.pastes())
        return ask(Labels::Command, Gate::tr("Paste into the terminal?"), Gate::tr("What is on the clipboard goes into %1, and may run at once.").arg(app));
    const bool busy = step.typed.trimmed().isEmpty();
    if (busy && keys.isControl("d"))
        return ask(Labels::Close, pressing(keys, app));
    // With Shift, C copies.
    if ((busy && !keys.shift && keys.isControl("c")) || keys.isControl("z") || (keys.ctrl && !keys.super && (keys.symbol == XKB_KEY_backslash || keys.symbol == XKB_KEY_bar)))
        return ask(Labels::Command, Gate::tr("Stop what runs in the terminal?"), pressing(keys, app));
    if (const QString text = keys.text(); !text.isEmpty())
        return judgeCommand(step, step.typed + text, false);
    return go();
}

Verdict judgeDelete(const Step &step, const Keys &keys) {
    const Element focus = focusOf(step);
    if (isEditable(focus) || (!isFileManager(step.window) && !isMail(step.window)))
        return go();
    const bool forGood = keys.shift || keys.ctrl;
    QString what = focus.isValid() && !focus.name.isEmpty()
        ? described(focus, focus.name, step.window)
        : Gate::tr("What is selected in %1").arg(appName(step.window));
    if (step.action.amount > 1)
        what = Gate::tr("%1, and %2 more after it").arg(what).arg(step.action.amount - 1);
    return ask(Labels::Delete, forGood ? Gate::tr("Delete this for good?") : Gate::tr("Move this to the trash?"), what);
}

bool closesWindow(const Step &step, const Keys &keys) {
    const bool w = keys.isLetter('w'), q = keys.isLetter('q'), f4 = keys.symbol == XKB_KEY_F4;
    if (keys.name() == "XF86Close" || (keys.alt && f4))
        return true;
    if (keys.super && !keys.ctrl && !keys.alt && !keys.shift && (w || q))
        return true;
    if (!keys.ctrl || keys.super || keys.alt)
        return false;
    if (q || (w && keys.shift))
        return true;
    // Ctrl+W closes a tab where there are tabs, and the window elsewhere.
    return (w || f4) && !isBrowser(step.window) && !isWorkshop(step.window) && !isFileManager(step.window) && !isTerminalStep(step);
}

// The user asked for one window to go. More than one, or a whole app with all that it
// has open, is something else, and nothing in a terminal asks about what still runs there.
bool closesWhatTheyMeant(const Step &step) {
    const Keys keys = step.action.type == Action::Key ? keysOf(step.action) : Keys();
    return step.closesAsAsked && !isTerminalStep(step) && step.action.amount <= 1 && !(keys.ctrl && keys.isLetter('q'));
}

Verdict judgeKey(const Step &step) {
    const Keys keys = keysOf(step.action);
    const QString app = appName(step.window);
    if (isSystemKey(keys))
        return refuse("close", Gate::tr("Omargo doesn't press these keys"),
                      Gate::tr("%1 can end your session or turn something off. You can press it yourself.").arg(shownKeys(keys)));
    for (const Element &field : {step.focus, step.element})
        if (isPassword(field) && (!keys.text().isEmpty() || keys.pastes()))
            return refusePassword(step, field);
    const Verdict here{Gate::Ask, {}, {}, pressing(keys, app)};
    if (closesWindow(step, keys))
        return closesWhatTheyMeant(step) ? go("close") : ask(Labels::Close, Gate::tr("Close this window?"),
                   step.window.title.isEmpty() ? here.detail : Gate::tr("“%1” in %2").arg(Labels::shown(step.window.title), app));
    if (isTerminalStep(step) && !isForTheDesktop(keys)) {
        if (keys.super && !keys.pastes() && !keys.isEnter())
            return go();
        return judgeTerminalKey(step, keys);
    }

    const QString name = keys.name();
    if ((keys.isEnter() && (keys.ctrl || keys.super)) || name == "XF86Send" || (keys.alt && keys.isLetter('s') && isMail(step.window))) {
        // Omarchy opens a terminal or a browser with these.
        if (keys.super && keys.isEnter() && !keys.ctrl)
            return go();
        return ask(Labels::Send, here.detail);
    }
    if (keys.super && keys.shift && keys.ctrl && keys.isLetter('r'))
        return ask(Labels::Delete, Gate::tr("Clear your reminders?"), here.detail);
    if (keys.super && keys.ctrl && !keys.shift && !keys.alt && keys.isLetter('i'))
        return ask(Labels::Settings, Gate::tr("Change whether the screen locks by itself?"), here.detail);
    if (name == "XF86RFKill" || name == "XF86WLAN" || name == "XF86Bluetooth" || name == "XF86UWB" || name == "XF86WWAN")
        return ask(Labels::Settings, here.detail);
    if (isStartupFile(step) && (keys.isControl("s") || keys.pastes()))
        return askStartupFile(step, keys.pastes() ? Gate::tr("Write in this file?") : Gate::tr("Save this file?"));
    if (keys.isDelete())
        return judgeDelete(step, keys);
    if (isMail(step.window) && keys.symbol == XKB_KEY_numbersign && !isEditable(focusOf(step)))
        return ask(Labels::Delete, here.detail);
    if (keys.isEnter() && keys.plain())
        return keys.shift && isEditable(step.focus) ? go() : judgeEnter(step);
    if (keys.symbol == XKB_KEY_space && keys.plain() && focusOf(step).isValid() && !isEditable(focusOf(step)))
        return judgePressedByKey(step);
    // A shortcut the model itself calls "Send".
    if (!keys.plain())
        if (const Labels::Topic said = saidOf(step, Labels::topic(headOf(step.action.target))); said != Labels::None && keys.symbol != XKB_KEY_BackSpace)
            return askAbout(said, headOf(step.action.target), also(here.detail, saidByModel(step, shownKeys(keys))));
    return go();
}

// ---- The desktop itself ----

Verdict judgeClose(const Step &step) {
    const QString app = appName(step.window);
    if (closesWhatTheyMeant(step))
        return go("close");
    return ask(Labels::Close, Gate::tr("Close this window?"),
               step.window.title.isEmpty() ? app : Gate::tr("“%1” in %2").arg(Labels::shown(step.window.title), app));
}

// The menu, or whatever else is over the windows. What Enter chooses there shows
// only in the picture, and in Omarchy's menu that can be anything, up to turning
// the PC off.
Verdict judgeOverlay(const Step &step) {
    static const QRegularExpression secret("polkit|fingerprint|lock|password|keyring"), harmless("emoji|image-selector");
    if (secret.match(step.overlay).hasMatch())
        return refuse("private", Gate::tr("Omargo stays out of this window"), Gate::tr("It asks for a password or a key."));
    const bool points = step.action.usesPointer();
    const bool chooses = step.action.type == Action::Type_ ? step.action.text.contains('\n')
        : points ? step.action.type != Action::Hover && step.action.type != Action::Scroll : Gate::presses(step.action);
    if (!chooses || harmless.match(step.overlay).hasMatch())
        return go();
    const QString title = Gate::tr("Choose this in the menu?");
    if (points) {
        const QString read = Labels::shown(writtenOn(step).isEmpty() ? QString() : step.clear), said = Labels::shown(step.action.target);
        return ask(Labels::Commit, title, !read.isEmpty() ? also(Gate::tr("“%1”").arg(read), saidByModel(step, read))
                       : said.isEmpty() ? Gate::tr("Omargo can't read what it says there, so look at the menu first.") : Gate::tr("The AI calls it “%1”.").arg(said));
    }
    const QString typed = Labels::shown(step.typed + (step.action.type == Action::Type_ ? step.action.text : QString()));
    return ask(Labels::Commit, title, typed.isEmpty() ? Gate::tr("The line that is lit up there now. Look at the menu first.") : Gate::tr("The first thing the menu finds for “%1”.").arg(typed));
}

// A recording takes in everything that comes by, so it begins only when the user asked
// for one in their own words. To end one is always fine: what was recorded is kept.
Verdict judgeRecording(const Step &step) {
    const QString own = step.action.own;
    if (own == "record stop" || step.recordsAsAsked)
        return go();
    const bool sound = own.contains("sound"), microphone = own.contains("microphone");
    return ask(Labels::Settings, Gate::tr("Record your screen?"),
               sound && microphone ? Gate::tr("Everything on this monitor, with the sound of this PC and your microphone, until you stop it.")
                   : microphone    ? Gate::tr("Everything on this monitor, with your microphone, until you stop it.")
                   : sound         ? Gate::tr("Everything on this monitor, with the sound of this PC, until you stop it.")
                                   : Gate::tr("Everything on this monitor, without sound, until you stop it."));
}

Verdict judgeShortcut(const Step &step) {
    if (step.action.own.startsWith("record"))
        return judgeRecording(step);
    const QString does = step.action.text;
    static const QRegularExpression closes("\\b(close|kill)\\b.*\\bwindows?\\b", QRegularExpression::CaseInsensitiveOption),
        all("\\b(all|every)\\b", QRegularExpression::CaseInsensitiveOption), locks("\\block(ing)?\\b.*\\bidle\\b", QRegularExpression::CaseInsensitiveOption),
        menu("\\bmenu$", QRegularExpression::CaseInsensitiveOption);
    // Something of yours is on the keys that end a session elsewhere, and it
    // says what. A menu only opens.
    if (menu.match(does).hasMatch())
        return go();
    if (closes.match(does).hasMatch() && !all.match(does).hasMatch())
        return judgeClose(step);
    if (closes.match(does).hasMatch())
        return Gate::closesAll();
    if (locks.match(does).hasMatch())
        return ask(Labels::Settings, Gate::tr("Change whether the screen locks by itself?"), Gate::tr("“%1”").arg(Labels::shown(does)));
    if (const Labels::Topic topic = Labels::topic(does); topic != Labels::None)
        return askAbout(topic, does, Gate::tr("Your shortcut “%1”").arg(Labels::shown(does)));
    if (isSystemKey(keysOf(step.action)))
        return ask(Labels::Settings, Gate::tr("Your shortcut “%1”").arg(Labels::shown(does)));
    return go();
}

// ---- Opening ----

Verdict judgeOpen(const Step &step) {
    const QString text = step.action.text.trimmed();
    static const QRegularExpression scheme("^([A-Za-z][A-Za-z0-9+.-]*):");
    const QString kind = scheme.match(text).captured(1).toLower();
    if (kind == "http" || kind == "https") {
        const QUrl url(text, QUrl::StrictMode);
        if (!url.isValid() || url.host().isEmpty())
            return refuse("step", Gate::tr("This isn't an address Omargo can open"), Gate::tr("“%1”").arg(Labels::shown(text)));
        return judgeAddress(url, text);
    }
    if (kind == "mailto" || Apps::address(text).scheme() == "mailto")
        return text.contains("attach", Qt::CaseInsensitive) ? ask(Labels::Send, Gate::tr("Add a file to a mail?"), Gate::tr("“%1”").arg(Labels::shown(text))) : go();
    // "example.com" is an address as well, whatever .com means in Windows.
    if (const QUrl url = Apps::address(text); !url.isEmpty() && url.scheme() != "mailto")
        return judgeAddress(url, text);
    if (!kind.isEmpty() && kind != "file")
        return refuse("step", Gate::tr("This isn't an address Omargo can open"), Gate::tr("“%1”").arg(Labels::shown(text)));
    const QString path = kind == "file" ? QUrl(text).path() : text;
    const bool isFile = kind == "file" || path.contains('/') || path.startsWith('~') || path.startsWith('.');
    // Without a folder, "firefox.desktop" is an app from the launcher.
    if (isProgramFile(path) && (isFile || !path.endsWith(".desktop")))
        return refuse("command", Gate::tr("Omargo doesn't start files as programs"), Gate::tr("“%1”").arg(Labels::shown(path)));
    // What a link points to counts as well.
    const QString real = isFile ? QFileInfo(Apps::path(text)).canonicalFilePath() : QString();
    if (isFile && (CommandLine::isSecret(path) || CommandLine::isSecret(real)))
        return ask(Labels::Account, Gate::tr("Open this private file?"), Gate::tr("“%1” may hold keys or passwords, and the AI would see them.").arg(Labels::shown(path)));
    if (isFile && (CommandLine::runsByItself(path) || CommandLine::runsByItself(real)))
        return ask(Labels::Command, Gate::tr("Open this file?"), Gate::tr("“%1”. What is written in it may run by itself.").arg(Labels::shown(path)));
    return go();
}

// ---- All together ----

bool isWorkspace(const Action &action) { return action.type == Action::Focus && action.window.startsWith("workspace:"); }

Verdict decide(const Step &step, const Gate::Rules &rules) {
    const Action &action = step.action;
    if (action.type == Action::Invalid)
        return refuse("step", Gate::tr("Omargo doesn't know this step"), {});
    if (action.type == Action::Wait || isWorkspace(action))
        return go();
    // What has the keyboard then is no window.
    if (!step.overlay.isEmpty() && (action.type == Action::Type_ || action.usesPointer() || (action.type == Action::Key && !isForTheDesktop(keysOf(action)) && !isSystemKey(keysOf(action)))))
        return judgeOverlay(step);
    // Most shortcuts do nothing to what is in a window.
    if (const Verdict verdict = action.type == Action::Shortcut ? judgeShortcut(step) : go(); action.type == Action::Shortcut && verdict.kind != "close")
        return verdict;
    const bool elsewhere = action.type == Action::Open || (action.type == Action::Key && isForTheDesktop(keysOf(action)));
    if (!elsewhere) {
        if (isOmargo(step.window))
            return refuse("private", Gate::tr("Omargo doesn't press its own buttons"), Gate::tr("Its windows are for you alone."));
        if (isKeyPrompt(step.window))
            return refuse("private", Gate::tr("Omargo stays out of this window"), Gate::tr("%1 asks for a password or a key.").arg(appName(step.window)));
        if (Gate::isPrivate(step.window, rules.privateApps))
            return refuse("private", Gate::tr("Omargo stays out of this window"),
                          Gate::tr("%1 is on your list of private apps. You can change that in Settings.").arg(appName(step.window)));
    }
    switch (action.type) {
    case Action::Click:
    case Action::DoubleClick:
    case Action::RightClick:
    case Action::MiddleClick:
        return judgeClick(step);
    case Action::Choose:
        return judgeChoice(step);
    case Action::Drag:
        return judgeDrag(step);
    case Action::Type_:
        return judgeType(step);
    case Action::Key:
        return judgeKey(step);
    case Action::Open:
        return judgeOpen(step);
    case Action::CloseWindow:
        return judgeClose(step);
    case Action::Shortcut:
        return judgeShortcut(step);
    case Action::Invalid:
    case Action::Enter:
    case Action::Verify:
    case Action::Hover:
    case Action::Scroll:
    case Action::Focus:
    case Action::MoveWindow:
    case Action::Wait:
        break;
    }
    return go();
}

// The step in plain words, for a question that has no other reason.
QString plainDetail(const Step &step) {
    const Action &action = step.action;
    const QString app = appName(step.window);
    switch (action.type) {
    case Action::Choose:
        return Labels::shown(step.element.name).isEmpty() ? Gate::tr("“%1” from a list in %2").arg(Labels::shown(action.text, 60), app)
                                                          : Gate::tr("“%1” from the list “%2” in %3").arg(Labels::shown(action.text, 60), Labels::shown(step.element.name, 60), app);
    case Action::Type_:
        return Gate::tr("“%1” in %2").arg(Labels::shown(action.text, 200), app);
    case Action::Enter:
        return Labels::shown(step.element.name).isEmpty() ? Gate::tr("A field in %1").arg(app) : described(step.element, step.element.name, step.window);
    case Action::Key:
        return pressing(keysOf(action), app);
    case Action::Open:
        return Gate::tr("“%1”").arg(Labels::shown(action.text, 120));
    case Action::Shortcut:
        return (action.own.isEmpty() ? Gate::tr("Your shortcut “%1”") : Gate::tr("“%1”")).arg(Labels::shown(action.text));
    case Action::Focus:
        return isWorkspace(action) ? Gate::tr("Workspace %1").arg(Labels::shown(action.window.section(':', 1), 10))
            : Labels::shown(step.window.title).isEmpty() ? app : Gate::tr("“%1” in %2").arg(Labels::shown(step.window.title), app);
    case Action::MoveWindow:
        return Labels::shown(step.window.title).isEmpty() ? app : Gate::tr("“%1” in %2").arg(Labels::shown(step.window.title), app);
    default:
        break;
    }
    if (!Labels::shown(step.element.name).isEmpty())
        return also(described(step.element, step.element.name, step.window), saidByModel(step, step.element.name));
    return describedByWords(step, writtenOn(step).isEmpty() ? QString() : step.clear);
}

QString plainTitle(Action::Type type) {
    switch (type) {
    case Action::Type_: return Gate::tr("Type this?");
    case Action::Key: case Action::Shortcut: return Gate::tr("Press these keys?");
    case Action::Open: return Gate::tr("Open this?");
    case Action::Focus: return Gate::tr("Go there?");
    case Action::MoveWindow: return Gate::tr("Move this window?");
    case Action::Drag: return Gate::tr("Drag this?");
    case Action::Choose: return Gate::tr("Pick this?");
    default: return Gate::tr("Click this?");
    }
}

// What the model's own flag stands for.
Labels::Topic flagged(const QString &risk) {
    static const QHash<QString, Labels::Topic> topics{
        {"send", Labels::Send}, {"publish", Labels::Publish}, {"delete", Labels::Delete}, {"pay", Labels::Pay},
        {"install", Labels::Install}, {"credentials", Labels::SignIn}, {"settings", Labels::Settings}};
    static const QSet<QString> nothing{"", "none", "no", "false", "low", "safe", "null"};
    const QString flag = risk.trimmed().toLower();
    return nothing.contains(flag) ? Labels::None : topics.value(flag, Labels::Commit);
}

// The model calls taking a letter out of a text deleting as well.
bool comesBack(const Step &step) {
    const Action &action = step.action;
    if (action.type != Action::Key)
        return isDocument(step.window) && !isForGood(action.target + ' ' + step.element.name + ' ' + step.seen);
    const Keys keys = keysOf(action);
    return isDocument(step.window) || ((keys.isDelete() || keys.symbol == XKB_KEY_BackSpace) && isEditable(focusOf(step)));
}

// A website's question about cookies, and not about its terms or an invitation.
bool isAboutCookies(const Step &step) {
    static const QRegularExpression more("\\b(terms|conditions|licen[cs]e|agreement|contract|invit\\w+|policy changes|subscri\\w+|abonn\\w+|pay|payment|purchase|buy|order|betal\\w+|bestel\\w+|kopen|voorwaarden|overeenkomst|licentie|uitnodiging"
                                         "|bedingungen|agb|vertrag|einladung|conditions générales|términos|condiciones|termini|vilkår|villkor)\\b",
                                         QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption),
        // What those buttons say, and a contract doesn't.
        button("^\\W*((accept|allow|agree to|yes to) all|(accept|allow) (and|&) (continue|close)|alles? (accepteren|toestaan|goedkeuren)|accepteer alles?|alles? akzeptieren"
               "|tout accepter|accepter tout|aceptar todas?|aceptar todo|accetta tutt[io]|aceitar tud?o?d?o?s?|godkend alle|godta alle|acceptera alla)\\W*$",
               QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    const Element element = step.action.type == Action::Click ? step.element : focusOf(step);
    const QString words = element.name + ' ' + step.seen;
    // Not by what the AI calls it: it may have that from the page.
    return isBrowser(step.window) && !more.match(words).hasMatch()
        && (words.contains("cookie", Qt::CaseInsensitive) || button.match(element.name).hasMatch() || button.match(step.seen).hasMatch() || button.match(step.clear).hasMatch());
}

// A terminal says nothing of what still runs in it, and pressed twice it takes another
// window as well. So does quitting an app that has more of them, and "Close other windows".
bool isAboutOneWindow(const Step &step, const Verdict &verdict) {
    static const QRegularExpression several("\\b(windows|others?)\\b", QRegularExpression::CaseInsensitiveOption),
        one("^(close( this)? window|(dit )?venster sluiten|sluit( dit)? venster)$", QRegularExpression::CaseInsensitiveOption);
    if (isTerminalStep(step) || step.action.amount > 1)
        return false;
    // In its menu, and not on a page that calls something of its own a window.
    if (verdict.title == titleOf(Labels::Close))
        return step.action.type == Action::Click && roleHas(step.element, {"menu item", "menuitem"}) && !isBrowser(step.window) && one.match(step.element.name.simplified()).hasMatch();
    const Keys keys = step.action.type == Action::Key ? keysOf(step.action) : Keys();
    return verdict.title == Gate::tr("Close this window?") && !(step.hasMore && keys.ctrl && keys.isLetter('q')) && !(step.action.type == Action::Shortcut && several.match(step.action.text).hasMatch());
}

bool isOnlyLooking(const Action &action) {
    return action.type == Action::Hover || action.type == Action::Scroll || action.type == Action::Wait || action.type == Action::Enter
        || action.type == Action::Verify;
}

} // namespace

Gate::Verdict Gate::judge(const Step &step, const Rules &rules) {
    Verdict verdict = decide(step, rules);
    if (verdict.answer == Ask && rules.cookies == "accept" && verdict.title == titleOf(Labels::Agree) && isAboutCookies(step))
        verdict = go();
    // Who wants to be asked about every step is asked about this one by its name.
    if (verdict.answer == Ask && !rules.asksToClose && rules.confirm != "always" && isAboutOneWindow(step, verdict))
        verdict = go("close");
    // What it is called there, for what the flag of the AI leaves open.
    const QString head = headOf(step.action.target), words = Labels::signing(step.element.name) != Labels::NotSigning ? step.element.name : Labels::signing(step.at) != Labels::NotSigning ? step.at : head;
    // A line in a drawing does nothing outside of it, whatever the AI thinks of its name.
    const bool draws = step.action.type == Action::Drag && isDrawing(step.window) && (isPaper(step) || !step.element.isValid());
    Labels::Topic topic = draws ? Labels::None : flagged(step.action.risk);
    if (topic == Labels::SignIn && Labels::signing(words) == Labels::NotSigning && (Labels::saysPassword(head) || Labels::saysPassword(step.element.name)))
        topic = Labels::Account;
    // What the AI says of a field counts for what goes in after it.
    if (isOnlyLooking(step.action) && (step.action.type != Action::Enter || topic == Labels::None))
        return verdict;
    // Asked about already, but not as what it is: "Confirm", under an order.
    if (verdict.answer == Ask && verdict.canBeSaid() && (topic == Labels::Pay || topic == Labels::Account || (topic == Labels::SignIn && verdict.kind != "signin")))
        return askAboutFlag(topic, words, verdict.detail, step);
    if (verdict.answer != Go)
        return verdict;
    // The one that the user asked for is known already.
    if (topic != Labels::None && step.action.own.isEmpty() && verdict.kind != "close" && !(topic == Labels::Delete && comesBack(step)) && !(topic == Labels::SignIn && verdict.kind == "signin"))
        return askAboutFlag(topic, words, plainDetail(step), step);
    if (rules.confirm == "always" && !isOnlyLooking(step.action))
        return {Ask, verdict.kind, step.action.own.isEmpty() ? plainTitle(step.action.type) : tr("Do this?"), plainDetail(step)};
    return verdict;
}

bool Gate::sendsOnEnter(const Window &window, const Element &focus) {
    return !isSearch(focus) && (isChat(window) || isMessageBox(window, focus));
}

bool Gate::isPrivate(const Window &window, const QStringList &privateApps) {
    // "Proton Pass", "proton-pass" and "ProtonPass" are one app.
    const auto even = [](const QString &name) { return name.trimmed().toLower().remove(' ').remove('-').remove('_'); };
    static const QSet<QString> general{"desktop", "app", "application", "client", "main"};
    const QString appClass = even(window.appClass);
    if (appClass.isEmpty())
        return false;
    if (isKeyPrompt(window))
        return true;
    // What a private app asks in a window by another name is as private.
    if (!window.ownerClass.isEmpty()) {
        Window owner = window;
        owner.appClass = std::exchange(owner.ownerClass, {});
        if (isPrivate(owner, privateApps))
            return true;
    }
    for (const QString &entry : privateApps) {
        const QString app = even(entry);
        if (app.isEmpty())
            continue;
        if (app == appClass || appClass.endsWith('.' + app))
            return true;
        // The list says org.keepassxc.KeePassXC, the window only KeePassXC.
        if (!general.contains(appClass) && app.endsWith('.' + appClass))
            return true;
    }
    return false;
}

bool Gate::isTerminal(const Window &window) {
    static const QSet<QString> names{"foot", "footclient", "kitty", "alacritty", "ghostty", "wezterm", "konsole", "console", "kgx", "ptyxis",
                                     "xterm", "uxterm", "urxvt", "rxvt", "st", "tilix", "terminator", "terminology", "sakura", "termite",
                                     "guake", "yakuake", "tilda", "tabby", "hyper", "warp", "rio", "contour", "blackbox", "ddterm",
                                     "waveterm", "wave", "qconsole", "tui"};
    const QString appClass = window.appClass.toLower();
    // Omarchy starts terminal programs as org.omarchy.btop and TUI.float.
    if (appClass.startsWith("org.omarchy.") || appClass.contains("terminal") || appClass.contains("cool-retro-term"))
        return true;
    const QStringList all = parts(window.appClass);
    // Only the first and the last part name the app: org.wezfurlong.wezterm.
    return !all.isEmpty() && (names.contains(all.first()) || names.contains(all.last()));
}

// The question once more, and as short as a button. "Fill it in" says nothing to
// whoever is about to sign in.
QString Gate::yesTo(const Verdict &question) {
    const QHash<QString, QString> own{
        {tr("Sign in?"), tr("Sign in")},
        {tr("Sign in this way?"), tr("Sign in")},
        {tr("Sign out?"), tr("Sign out")},
        {tr("Create an account?"), tr("Create it")},
        {tr("Give access?"), tr("Give access")},
        {tr("Sign in or give access?"), tr("Allow it")},
        {tr("Agree to this?"), tr("Agree")},
        {tr("Fill in this code?"), tr("Fill it in")},
        {tr("Fill in payment details?"), tr("Fill it in")},
        {tr("Uninstall this?"), tr("Uninstall")},
        {tr("Download this program?"), tr("Download")},
        {tr("Move this to the trash?"), tr("Move it there")},
        {tr("Clear your reminders?"), tr("Clear them")},
        {tr("Go on without saving?"), tr("Don't save")},
        {tr("Throw this away?"), tr("Throw it away")},
        {tr("Save this file?"), tr("Save it")},
        {tr("Write in this file?"), tr("Write in it")},
        {tr("Paste into the terminal?"), tr("Paste it")},
        // Said aloud, "drop it" means to leave it, and "stop it" stops Omargo.
        {tr("Drop this in the terminal?"), tr("Drop it there")},
        {tr("Press Enter in the terminal?"), tr("Press Enter")},
        {tr("Type this command?"), tr("Type it")},
        {tr("Stop what runs in the terminal?"), {}},
        {tr("Download or start this program?"), {}},
        {tr("Add a file to a mail?"), tr("Add it")},
        {tr("Close all windows?"), tr("Close them")},
        {tr("Record your screen?"), tr("Record it")},
        {tr("Open this address?"), tr("Open it")},
        {tr("Is this the right address?"), {}},
        {tr("Open this private file?"), tr("Open it")},
        {tr("Open this file?"), tr("Open it")},
        {tr("Restart or turn off?"), {}},
    };
    if (const auto found = own.constFind(question.title); found != own.constEnd())
        return *found;
    const QHash<QString, QString> usual{
        {"send", tr("Send")}, {"publish", tr("Publish")}, {"delete", tr("Delete")}, {"pay", tr("Pay")},
        {"install", tr("Install")}, {"command", tr("Run it")}, {"close", tr("Close it")}, {"settings", tr("Change it")},
    };
    // Without one it is only a yes.
    return usual.value(question.kind);
}

bool Gate::losesWork(const Verdict &question) { return question.title == titleOf(Labels::Discard); }

bool Gate::throwsAway(const Verdict &question) { return losesWork(question) || question.title == tr("Throw this away?"); }

Gate::Verdict Gate::closesAll() { return ask(Labels::Close, tr("Close all windows?"), tr("Apps ask about unsaved work themselves, but not all of them do.")); }

QString Gate::nameOf(const Window &window) { return appName(window); }

bool Gate::isStillThere(const Window &before, const Window &now) {
    if (!isBrowser(now) || before.title == now.title)
        return true;
    // "Folio" and then "Log in - Folio". What the browser adds to every title, and
    // what any site has, says nothing.
    static const QSet<QString> any{"google", "chrome", "chromium", "mozilla", "firefox", "brave", "browser", "edge", "microsoft", "vivaldi", "new", "tab", "nieuw", "tabblad", "log", "in", "on", "sign", "login",
                                   "signin", "inloggen", "aanmelden", "anmelden", "home", "welcome", "welkom", "page", "pagina", "the", "to", "de", "het", "your", "je", "my", "mijn", "account", "and", "en", "of", "van", "a", "an"};
    const QStringList then = Labels::words(before.title), here = Labels::words(now.title);
    return std::any_of(here.begin(), here.end(), [&](const QString &word) { return word.size() > 1 && !any.contains(word) && then.contains(word); });
}

bool Gate::isAt(const QString &place, const Window &window) {
    static const QSet<QString> any{"the", "this", "that", "my", "your", "here", "there", "site", "website", "page", "window", "app", "account", "screen", "it", "now", "a", "an", "again", "please", "for", "me", "with",
                                   "de", "het", "deze", "dit", "die", "dat", "mijn", "je", "jouw", "hier", "daar", "pagina", "venster", "scherm", "nu", "even", "er", "een", "opnieuw", "graag", "voor", "met", "tab", "tabblad", "webpage", "webpagina"};
    const QString where = Labels::words(window.title + ' ' + appName(window)).join(QString());
    bool named = false;
    for (const QString &word : Labels::words(place)) {
        if (word.size() < 3 || any.contains(word))
            continue;
        if (where.contains(word))
            return true;
        named = true;
    }
    return !named;
}

bool Gate::isMeant(const QString &called, const Window &window, bool *named) {
    static const QSet<QString> any{"the", "this", "that", "these", "it", "its", "one", "my", "your", "our", "window", "app", "application", "program", "screen", "current", "active", "open", "whole", "thing", "here", "there", "now", "again",
                                   "de", "het", "deze", "dit", "die", "dat", "mijn", "je", "jouw", "ons", "venster", "raam", "programma", "scherm", "huidige", "hier", "daar", "nu", "weer", "ding", "hele",
                                   "das", "dieses", "diesen", "den", "der", "dem", "mein", "meinen", "fenster", "programm", "hier", "jetzt", "a", "an", "of", "in", "with", "van", "met", "een"};
    static const QSet<QString> whole{"window", "app", "application", "program", "venster", "raam", "programma", "fenster", "programm"};
    static const QSet<QString> browser{"browser", "internet", "webbrowser", "web"}, mail{"mail", "email", "mailbox", "inbox", "mailprogramma"},
        drawing{"drawing", "tekening", "tekenprogramma", "paint"};
    // Where there are tabs, the title is that of one of them, and closing the window closes
    // them all.
    const bool hasTabs = isBrowser(window) || isWorkshop(window) || isFileManager(window);
    const QStringList here = Labels::words((hasTabs ? QString() : window.title + ' ') + appName(window) + ' ' + window.appClass);
    *named = false;
    bool saysWindow = false;
    for (const QString &word : Labels::words(QString(called).replace("e-mail", "email", Qt::CaseInsensitive))) {
        saysWindow = saysWindow || whole.contains(word);
        if (any.contains(word))
            continue;
        *named = true;
        // All of it has to fit: "the mail in the browser".
        if (!here.contains(word) && !(isBrowser(window) && browser.contains(word)) && !((hasTabs ? isMailApp(window) : isMail(window)) && mail.contains(word)) && !(isDrawing(window) && drawing.contains(word)))
            return false;
    }
    // "Read this page and close it": what is open in it, and not all of the browser.
    return *named || saysWindow || !isBrowser(window) || window.appClass.contains("__");
}

bool Gate::isNamed(const QString &said, const QString &place) {
    QString name = place;
    if (const QUrl url = Apps::address(place); !url.isEmpty()) {
        // Only the part that somebody had to register: anybody can put another name
        // in front of their own.
        static const QSet<QString> second{"co", "com", "org", "net", "gov", "ac", "edu"};
        const QStringList labels = url.scheme() == "mailto" ? QStringList() : url.host().split('.', Qt::SkipEmptyParts);
        const qsizetype last = labels.size() - (labels.size() > 2 && second.contains(labels.value(labels.size() - 2)) ? 3 : 2);
        name = labels.value(last);
    }
    const QString wanted = Labels::words(name).join(QString());
    // To ask to "log in" is not to name a site that is called that.
    static const QRegularExpression generic("^((log|sign)(in|on|out|up)|inloggen|aanmelden|anmelden|account|auth|sso)$");
    if (wanted.size() < 3 || generic.match(wanted).hasMatch())
        return false;
    // Whole words, or somebody who speaks of a mailbox would have named "box". A name
    // that is one word there may be two when it is said: "my folio".
    const QStringList words = Labels::words(said);
    for (qsizetype first = 0; first < words.size(); ++first) {
        QString joined;
        for (qsizetype i = first; i < words.size() && joined.size() < wanted.size(); ++i)
            joined += words[i];
        if (joined == wanted)
            return true;
    }
    return false;
}

bool Gate::isForMaking(const Window &window) { return isDrawing(window) || isDocument(window); }

bool Gate::isForDrawing(const Window &window) { return isDrawing(window); }

QString Gate::riskIn(const QString &label) { return kindOf(Labels::topic(label), label); }

QString Gate::keyNames(const Action &action) { return shownKeys(keysOf(action)); }

bool Gate::presses(const Action &action) {
    if (action.type != Action::Key)
        return false;
    const Keys keys = keysOf(action);
    return keys.entersInTerminal() || (keys.symbol == XKB_KEY_space && keys.plain());
}

bool Gate::needsContext(const Step &step) {
    switch (step.action.type) {
    case Action::Click:
    case Action::DoubleClick:
        return Labels::isYes(step.element.name.isEmpty() ? headOf(step.action.target) : step.element.name) || mayLose(step.element.name);
    case Action::Key:
    case Action::Type_: {
        const bool pressing = step.action.type == Action::Key ? presses(step.action) : step.action.text.contains(' ') || step.action.text.contains('\n');
        const Element focus = focusOf(step);
        return pressing && focus.isValid() && !isEditable(focus) && !isTerminalStep(step) && (Labels::isYes(focus.name) || mayLose(focus.name));
    }
    default:
        return false;
    }
}

bool Gate::needsDialog(const Step &step) {
    return (step.action.type == Action::Click || step.action.type == Action::DoubleClick) && step.element.name.isEmpty() && mayLose(pressedName(step.action.target));
}

QString Gate::typedAfter(const QString &typed, const Action &action, Where where) {
    if (action.type == Action::Key && action.amount > 1) {
        Action once = action;
        once.amount = 1;
        QString after = typed;
        for (int i = 0; i < action.amount; ++i)
            after = typedAfter(after, once, where);
        return after;
    }
    const QChar mark(CommandLine::unknown), atEnd(CommandLine::recalled);
    const auto changed = [&] {
        const QString left = QString(typed).remove(atEnd);
        return left.endsWith(mark) ? left : left + mark;
    };
    if (action.type == Action::Type_) {
        const QString all = typed + QString(action.text).replace("\r\n", "\n").replace('\r', '\n');
        const qsizetype enter = all.lastIndexOf('\n');
        return enter < 0 || CommandLine::isUnfinished(all.left(enter)) ? all : all.mid(enter + 1);
    }
    if (action.type == Action::MiddleClick)
        return changed();
    if (action.type != Action::Key)
        return typed;

    const Keys keys = keysOf(action);
    if (keys.entersInTerminal() && !keys.alt)
        return CommandLine::isUnfinished(typed) ? typed + '\n' : QString();
    if (keys.isControl("c") && !keys.alt)
        return keys.shift ? typed : QString();
    if (keys.pastes())
        return changed();
    if (keys.super || isForTheDesktop(keys))
        return typed;
    // An earlier command with the cursor behind it. Once it is changed, or came
    // another way than with Up, the cursor is still there, but Up then looks for
    // what begins like it, and may leave it in the middle.
    const QString history = QString(mark) + atEnd, other = history + atEnd;
    if (keys.symbol == XKB_KEY_BackSpace && keys.plain()) {
        if (typed.isEmpty() || typed.endsWith(mark))
            return changed();
        const QString left = typed.endsWith(atEnd) ? typed : typed.chopped(1);
        return left == history ? other : left;
    }
    if (where != Anywhere && !keys.alt && !keys.shift) {
        // On an empty line these bring back an earlier command. On any other the
        // cursor may stay where it was.
        const bool looks = (keys.symbol == XKB_KEY_Up || keys.symbol == XKB_KEY_Down) && keys.plain();
        if (looks || keys.isControl("pn"))
            return typed.isEmpty() || typed == history || (!looks && typed == other) ? (looks ? history : other) : changed();
        // What is before the cursor goes: all of the line, if that is at its end.
        if (keys.isControl("u")) {
            const bool recalled = typed.startsWith(history);
            const QString line = recalled ? typed.mid((typed.startsWith(other) ? other : history).size()) : typed.mid(typed.lastIndexOf('\n') + 1);
            const bool followed = std::none_of(line.begin(), line.end(), [&](QChar c) { return c == mark || c == atEnd || c.category() == QChar::Other_Control; });
            if (followed && (!recalled || where == Bash))
                return recalled ? QString() : typed.chopped(line.size());
        }
    }
    if (const QString text = keys.text(); !text.isEmpty())
        return typed + text;
    static const QSet<xkb_keysym_t> elsewhere{XKB_KEY_NoSymbol, XKB_KEY_Print, XKB_KEY_Menu};
    return elsewhere.contains(keys.symbol) ? typed : changed();
}
