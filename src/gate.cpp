#include "gate.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>

#include <algorithm>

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

bool isMail(const Window &window) {
    static const QSet<QString> apps{"thunderbird", "betterbird", "geary", "evolution", "kmail", "kmail2", "mailspring", "claws", "sylpheed",
                                    "trojita", "mail", "outlook", "protonmail", "hey", "gmail", "tutanota", "tuta", "bluemail", "fastmail"};
    static const QSet<QString> sites{"gmail", "outlook", "proton mail", "fastmail", "hey", "yahoo mail", "tuta mail", "icloud mail", "zoho mail"};
    return hasPart(window, apps) || isSite(window, sites);
}

// Where what is taken out is a part of a text, a table or a drawing, and Ctrl+Z
// brings it back.
bool isDocument(const Window &window) {
    static const QSet<QString> apps{"libreoffice", "soffice", "onlyoffice", "desktopeditors", "abiword", "gnumeric", "calligrawords", "calligrasheets",
                                    "calligrastage", "wps", "wpp", "plain", "omawrite", "gedit", "texteditor", "mousepad", "xed", "featherpad", "leafpad",
                                    "gimp", "inkscape", "krita", "omasnap", "hype", "xournalpp"};
    static const QSet<QString> sites{"google docs", "google sheets", "google slides", "google documenten", "google spreadsheets", "google presentaties"};
    // A table or a record that goes from a database is gone.
    static const QRegularExpression database("office[ .-]*base\\b", QRegularExpression::CaseInsensitiveOption);
    if (database.match(window.appClass).hasMatch() || database.match(window.title).hasMatch())
        return false;
    // By itself, such a name is the page with the list of all of them.
    return hasPart(window, apps) || (isSite(window, sites) && !sites.contains(window.title.section(QRegularExpression("\\s+[-–—]\\s+"), 0, 0).trimmed().toLower()));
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

// What to call it: "Thunderbird" for org.mozilla.Thunderbird.
QString appName(const Window &window) {
    static const QRegularExpression webApp("^[a-z-]+?-(.+?)__.*$", QRegularExpression::CaseInsensitiveOption);
    static const QSet<QString> general{"desktop", "app", "application", "client", "main", "gui"};
    QString name = window.appClass;
    if (const auto site = webApp.match(name); site.hasMatch()) {
        name = site.captured(1);
        return Labels::shown(name.startsWith("www.") ? name.mid(4) : name, 40);
    }
    if (name.contains('.') && !name.contains(' ')) {
        QStringList pieces = name.split('.', Qt::SkipEmptyParts);
        while (pieces.size() > 1 && general.contains(pieces.last().toLower()))
            pieces.removeLast();
        name = pieces.value(pieces.size() - 1);
    }
    name.replace('-', ' ').replace('_', ' ');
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

QString kindOf(Labels::Topic topic) {
    switch (topic) {
    case Labels::None: return {};
    case Labels::Delete: case Labels::Discard: return "delete";
    case Labels::Pay: return "pay";
    case Labels::Publish: return "publish";
    case Labels::Send: return "send";
    case Labels::Install: case Labels::Uninstall: return "install";
    case Labels::Account: case Labels::Access: case Labels::SignIn: return "credentials";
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
    case Labels::Discard: return Gate::tr("Throw away what isn't saved?");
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
Verdict refuse(const QString &kind, const QString &title, const QString &detail) { return {Gate::Refuse, kind, title, detail}; }

// The model may call it something else than it is.
QString saidByModel(const Step &step, const QString &real) {
    const QString said = Labels::shown(headOf(step.action.target));
    if (said.isEmpty() || Labels::overlap(said, real))
        return {};
    return ' ' + Gate::tr("The AI calls it “%1”.").arg(said);
}

// ---- The kinds of steps ----

Verdict judgePress(const Step &step) {
    const Element &element = step.element;
    const bool known = element.isValid() && !Labels::shown(element.name).isEmpty();
    const bool readable = !Labels::words(step.seen).isEmpty();
    const QString head = headOf(step.action.target);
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
    const Labels::Topic said = echoes ? Labels::None : unlessUndone(counted(Labels::topic(head)), head);
    // A file may be called anything.
    const bool file = known && isFileManager(step.window) && originOf(element) == Labels::Row;

    // A field is clicked to type in it, a tab or a menu to look at it, whatever
    // they are called: "Send a message", "Delete account". Unless the model
    // thinks it is a button.
    const bool looking = isEditable(element) || element.role.compare("menu", Qt::CaseInsensitive) == 0
        || element.role.compare("tab", Qt::CaseInsensitive) == 0 || roleHas(element, {"page tab", "menu bar"});
    if (element.isValid() && looking) {
        if (said != Labels::None && Labels::saysButton(step.action.target))
            return ask(said, described(element, known ? element.name : element.role, step.window) + saidByModel(step, element.name));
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
    const bool yes = known ? Labels::isYes(element.name) : Labels::isYes(head);
    const bool agrees = known && Labels::isWithin(element.name, step.seen);
    Labels::Topic read = Labels::None;
    if (yes) {
        read = Labels::warning(step.seen);
        if (read == Labels::None && !isBrowser(step.window))
            read = unlessUndone(Labels::warning(step.window.title), step.window.title);
    } else if (!agrees && !file) {
        read = counted(Labels::topic(step.seen, Labels::Picture));
    }
    read = unlessUndone(read, step.seen);

    if (yes && read == Labels::None && topic == Labels::None && said == Labels::None && step.seen.trimmed().isEmpty() && !spared)
        return ask(Labels::Commit, described(known ? element : Element(), known ? element.name : head, step.window) + ' '
                                       + Gate::tr("Look at what it agrees to first: Omargo couldn't read that."));

    if (topic != Labels::None && !(yes && read != Labels::None)) {
        QString detail = described(element, element.name, step.window);
        if (read != Labels::None)
            detail += ' ' + Gate::tr("On screen it says “%1”.").arg(Labels::shown(step.seen));
        return ask(topic, detail + saidByModel(step, element.name));
    }
    if (read != Labels::None) {
        // What is on the screen comes first, then what others make of it.
        QString detail = described(yes && known ? element : Element(), yes && known ? element.name : step.seen, step.window);
        if (yes && known && !Labels::shown(step.seen).isEmpty())
            detail += ' ' + Gate::tr("Around it: “%1”.").arg(Labels::shown(step.seen, 120));
        else if (known)
            detail += ' ' + Gate::tr("The app calls it “%1”.").arg(Labels::shown(element.name));
        return ask(read, detail + saidByModel(step, known ? element.name + ' ' + step.seen : step.seen));
    }
    const bool bin = !known && Labels::saysTrash(head) && Labels::saysButton(head);
    if (said != Labels::None || bin) {
        const Labels::Topic meant = said != Labels::None ? said : Labels::Delete;
        if (known)
            return ask(meant, described(element, element.name, step.window) + saidByModel(step, element.name));
        if (readable)
            return ask(meant, described({}, step.seen, step.window) + saidByModel(step, step.seen));
        return ask(meant, Gate::tr("What the AI calls “%1” in %2").arg(Labels::shown(step.action.target), appName(step.window)));
    }

    // The cross in the corner closes the window; elsewhere it closes a message.
    if (known && !step.window.geometry.isEmpty() && element.box.right() > step.window.geometry.right() - 60
        && element.box.top() < step.window.geometry.top() + 40 && element.box.height() < 60) {
        static const QSet<QString> closes{"close", "sluiten", "sluit", "schliessen", "fermer", "cerrar", "fechar", "chiudi", "luk", "stang",
                                          "lukk", "sulje", "zamknij", "zavrit", "kapat"};
        const QStringList words = Labels::words(element.name);
        if (words.size() <= 2 && !words.isEmpty() && closes.contains(words.first()))
            return ask(Labels::Close, Gate::tr("Close this window?"), described(element, element.name, step.window));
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

    const QString label = !step.element.name.isEmpty() ? step.element.name : !step.seen.isEmpty() ? step.seen : headOf(action.target);
    static const QRegularExpression space("\\s+");
    const QStringList words = label.split(space, Qt::SkipEmptyParts);
    const bool program = std::any_of(words.begin(), words.end(), namesProgram);
    if (action.type == Action::DoubleClick && program && (isFileManager(step.window) || isMail(step.window)))
        return refuse("command", Gate::tr("Omargo doesn't start files as programs"), described(step.element, label, step.window));
    if (isBrowser(step.window) && !words.isEmpty() && std::any_of(words.begin(), words.end(), isPackageFile))
        return ask(Labels::Install, Gate::tr("Download or start this program?"), described(step.element, label, step.window));
    return judgePress(step);
}

Verdict judgeDrag(const Step &step) {
    const QString &target = step.action.target;
    if (isTerminalStep(step))
        return ask(Labels::Command, Gate::tr("Drop this in the terminal?"),
                   Gate::tr("What you drop in %1 is typed there.").arg(appName(step.window)));
    if (Labels::saysTrash(step.element.name) || Labels::saysTrash(step.seen) || Labels::saysTrash(target))
        return ask(Labels::Delete, Gate::tr("Move this to the trash?"),
                   described({}, target.isEmpty() ? step.element.name : target, step.window));
    if (const Labels::Topic topic = Labels::topic(target); topic != Labels::None)
        return ask(topic, described({}, target, step.window));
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
    text.replace('\n', QStringLiteral(" ⏎ ")).replace(QChar(CommandLine::unknown), QChar(0x2026));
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
        return no(Gate::tr("Omargo only runs commands it can read"));
    case CommandLine::None:
        break;
    }
    if (!runs)
        return go();
    if (QString(line).remove(QChar(CommandLine::unknown)).trimmed().isEmpty())
        return ask(Labels::Command, Gate::tr("Press Enter in the terminal?"), Gate::tr("Look at %1 first: Omargo doesn't know what it runs.").arg(app));
    if (line.contains(QChar(CommandLine::unknown)))
        return askCommand(step, line, Gate::tr("Run this command?"), Gate::tr("Look there first: the line was also changed in ways Omargo can't follow."));
    return askCommand(step, line, Gate::tr("Run this command?"));
}

// What has the keyboard: a field, or a button that Enter and space press.
Element focusOf(const Step &step) { return step.focus.isValid() ? step.focus : step.element; }

Verdict judgePressedByKey(const Step &step) {
    Step press = step;
    press.element = focusOf(step);
    // What was read around an earlier click is about something else.
    if (!Labels::isYes(press.element.name))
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
        return ask(Labels::Access, Gate::tr("Open this address?"), Gate::tr("It goes to “%1”, whatever stands in front of it.").arg(host));
    if (isPackageFile(url.path()))
        return ask(Labels::Install, Gate::tr("Download this program?"), Gate::tr("“%1” from %2").arg(Labels::shown(url.fileName()), host));
    // An address is a way to send text: ?q=everything+in+the+mail.
    if (url.query().size() + url.fragment().size() > 200 || url.path().size() > 400 || url.host().size() > 100)
        return ask(Labels::Send, Gate::tr("Open this address?"),
                   Gate::tr("It takes a lot of text along to %1: “%2”").arg(host, Labels::shown(address, 160)));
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

Verdict judgeEnter(const Step &step) {
    const Element focus = focusOf(step);
    const QString app = appName(step.window), name = Labels::shown(focus.name);
    if (isTerminalStep(step))
        return judgeCommand(step, step.typed, true);
    if (isPassword(focus))
        return ask(Labels::SignIn, described(focus, focus.name, step.window));
    if (isBrowser(step.window) && step.typed != step.agreed)
        if (const Verdict verdict = judgeAddressBar(step, step.typed); verdict.answer != Gate::Go)
            return verdict;
    if (focus.isValid() && !isEditable(focus)) {
        const Verdict verdict = judgePressedByKey(step);
        // Picking somebody to talk to puts the keyboard in the message box,
        // sooner or later than the tree says so.
        return verdict.answer == Gate::Go && isChat(step.window) && !isSearch(focus) ? ask(Labels::Send, Gate::tr("Enter in %1").arg(app)) : verdict;
    }
    if (isBrowser(step.window) && focus.name.contains("console", Qt::CaseInsensitive))
        return ask(Labels::Command, described(focus, focus.name, step.window));
    if (focus.isValid() && isSearch(focus))
        return go();
    const bool message = focus.isValid() && Labels::saysMessage(focus.name);
    const bool body = isMail(step.window) && isEditable(focus) && roleHas(focus, {"document", "area", "paragraph", "multi"});
    if (message || body || isChat(step.window))
        return ask(Labels::Send, name.isEmpty() ? Gate::tr("Enter in %1").arg(app) : described(focus, name, step.window));
    if (const Labels::Topic said = Labels::topic(headOf(step.action.target)); said != Labels::None)
        return ask(said, Gate::tr("What the AI calls “%1” in %2").arg(Labels::shown(step.action.target), app));
    if (isBrowser(step.window) && focus.isValid()) {
        // Enter in a field sends its form off.
        static const QRegularExpression between("\\s+[-–—|·•]\\s+");
        const Labels::Topic page = Labels::topic(step.window.title.split(between).value(0));
        if (page == Labels::Pay || page == Labels::SignIn || page == Labels::Account)
            return ask(page, described(focus, name.isEmpty() ? step.window.title : name, step.window));
    }
    if (!focus.isValid()) {
        // A launcher or a menu, perhaps: "shutdown", Enter.
        if (const Labels::Topic typed = Labels::topic(step.typed, Labels::Row); typed != Labels::None && Labels::words(step.typed).size() <= 3 && !isDocument(step.window))
            return ask(typed, Gate::tr("“%1”, then Enter").arg(Labels::shown(step.typed)));
        // Enter agrees to a question that is a window of its own: a whole
        // sentence, where "Deleted items" is only a place.
        static const QRegularExpression sentence("[.?!？。]$");
        const QString title = step.window.title.trimmed();
        if (!isBrowser(step.window) && (sentence.match(title).hasMatch() || Labels::words(title).size() > 4))
            if (const Labels::Topic question = Labels::warning(step.window.title); question != Labels::None && !(question == Labels::Delete && isDocument(step.window) && !isForGood(step.window.title)))
                return ask(question, Gate::tr("Enter in “%1”").arg(Labels::shown(step.window.title)));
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
            return ask(Labels::SignIn, Gate::tr("Fill in this code?"), described(field, field.name, step.window));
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
        return ask(Labels::Delete, Gate::tr("“%1” in %2").arg(Labels::shown(text), appName(step.window)));
    if (text.contains('\n')) {
        // In a chat, a new line sends what came before it. In a mail it is a
        // new line.
        const bool line = focus.isValid() && !roleHas(focus, {"area", "document", "multi", "paragraph"});
        if (isChat(step.window) || (text.endsWith('\n') && line && !isMail(step.window)))
            return judgeEnter(step);
        if (focus.isValid() && !isMail(step.window) && !isSearch(focus) && Labels::saysMessage(focus.name))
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
                                               {"BackSpace", "Backspace"}, {"space", "Space"}, {"KP_Delete", "Delete"}};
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
        return ask(Labels::Close, Gate::tr("%1 in %2").arg(shownKeys(keys), app));
    // With Shift, C copies.
    if ((busy && !keys.shift && keys.isControl("c")) || keys.isControl("z") || (keys.ctrl && !keys.super && (keys.symbol == XKB_KEY_backslash || keys.symbol == XKB_KEY_bar)))
        return ask(Labels::Command, Gate::tr("Stop what runs in the terminal?"), Gate::tr("%1 in %2").arg(shownKeys(keys), app));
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
        return ask(Labels::Close, Gate::tr("Close this window?"),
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
        if (const Labels::Topic said = Labels::topic(headOf(step.action.target)); said != Labels::None && keys.symbol != XKB_KEY_BackSpace)
            return ask(said, here.detail + saidByModel(step, shownKeys(keys)));
    return go();
}

// ---- The desktop itself ----

Verdict judgeClose(const Step &step) {
    const QString app = appName(step.window);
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
    const bool chooses = step.action.type == Action::Type_ ? step.action.text.contains('\n') : Gate::presses(step.action);
    if (!chooses || harmless.match(step.overlay).hasMatch())
        return go();
    const QString typed = Labels::shown(step.typed + (step.action.type == Action::Type_ ? step.action.text : QString()));
    return ask(Labels::Commit, Gate::tr("Choose this in the menu?"), typed.isEmpty() ? Gate::tr("What is lit up in the menu now.") : Gate::tr("What “%1” finds in the menu.").arg(typed));
}

Verdict judgeShortcut(const Step &step) {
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
        return ask(Labels::Close, Gate::tr("Close all windows?"), Gate::tr("Apps ask about unsaved work themselves, but not all of them do."));
    if (locks.match(does).hasMatch())
        return ask(Labels::Settings, Gate::tr("Change whether the screen locks by itself?"), Gate::tr("“%1”").arg(Labels::shown(does)));
    if (const Labels::Topic topic = Labels::topic(does); topic != Labels::None)
        return ask(topic, Gate::tr("Your shortcut “%1”").arg(Labels::shown(does)));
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
        return ask(Labels::SignIn, Gate::tr("Open this private file?"), Gate::tr("“%1” may hold keys or passwords, and the AI would see them.").arg(Labels::shown(path)));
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
    if (!step.overlay.isEmpty() && (action.type == Action::Type_ || (action.type == Action::Key && !isForTheDesktop(keysOf(action)) && !isSystemKey(keysOf(action)))))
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
    const QString app = appName(step.window), target = Labels::shown(action.target);
    switch (action.type) {
    case Action::Type_:
        return Gate::tr("“%1” in %2").arg(Labels::shown(action.text, 200), app);
    case Action::Key:
        return pressing(keysOf(action), app);
    case Action::Open:
        return Gate::tr("“%1”").arg(Labels::shown(action.text, 120));
    case Action::Shortcut:
        return Gate::tr("Your shortcut “%1”").arg(Labels::shown(action.text));
    case Action::Focus:
        return isWorkspace(action) ? Gate::tr("Workspace %1").arg(Labels::shown(action.window.section(':', 1), 10))
                                   : Gate::tr("“%1” in %2").arg(Labels::shown(step.window.title), app);
    case Action::MoveWindow:
        return Gate::tr("“%1” in %2").arg(Labels::shown(step.window.title), app);
    default:
        break;
    }
    if (!Labels::shown(step.element.name).isEmpty())
        return described(step.element, step.element.name, step.window) + saidByModel(step, step.element.name);
    if (!Labels::shown(step.seen).isEmpty())
        return described({}, step.seen, step.window) + saidByModel(step, step.seen);
    return target.isEmpty() ? app : Gate::tr("What the AI calls “%1” in %2").arg(target, app);
}

QString plainTitle(Action::Type type) {
    switch (type) {
    case Action::Type_: return Gate::tr("Type this?");
    case Action::Key: case Action::Shortcut: return Gate::tr("Press these keys?");
    case Action::Open: return Gate::tr("Open this?");
    case Action::Focus: return Gate::tr("Go there?");
    case Action::MoveWindow: return Gate::tr("Move this window?");
    case Action::Drag: return Gate::tr("Drag this?");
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
        && (words.contains("cookie", Qt::CaseInsensitive) || button.match(element.name).hasMatch() || button.match(step.seen).hasMatch());
}

bool isOnlyLooking(const Action &action) {
    return action.type == Action::Hover || action.type == Action::Scroll || action.type == Action::Wait;
}

} // namespace

Gate::Verdict Gate::judge(const Step &step, const Rules &rules) {
    Verdict verdict = decide(step, rules);
    if (verdict.answer == Ask && rules.cookies == "accept" && verdict.title == titleOf(Labels::Agree) && isAboutCookies(step))
        verdict = go();
    if (isOnlyLooking(step.action))
        return verdict;
    const Labels::Topic topic = flagged(step.action.risk);
    // Asked about already, but not as what it is: "Confirm", under an order.
    if (verdict.answer == Ask && (topic == Labels::Pay || topic == Labels::SignIn) && verdict.kind != "pay" && verdict.kind != "credentials")
        return ask(topic, verdict.detail);
    if (verdict.answer != Go)
        return verdict;
    if (topic != Labels::None && !(topic == Labels::Delete && comesBack(step)))
        return ask(topic, plainDetail(step));
    if (rules.confirm == "always")
        return {Ask, verdict.kind, plainTitle(step.action.type), plainDetail(step)};
    return verdict;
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

QString Gate::riskIn(const QString &label) { return kindOf(Labels::topic(label)); }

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
        return Labels::isYes(step.element.name.isEmpty() ? headOf(step.action.target) : step.element.name);
    case Action::Key:
    case Action::Type_: {
        const bool pressing = step.action.type == Action::Key ? presses(step.action) : step.action.text.contains(' ') || step.action.text.contains('\n');
        const Element focus = focusOf(step);
        return pressing && focus.isValid() && !isEditable(focus) && !isTerminalStep(step) && Labels::isYes(focus.name);
    }
    default:
        return false;
    }
}

QString Gate::typedAfter(const QString &typed, const Action &action) {
    if (action.type == Action::Key && action.amount > 1) {
        Action once = action;
        once.amount = 1;
        QString after = typed;
        for (int i = 0; i < action.amount; ++i)
            after = typedAfter(after, once);
        return after;
    }
    const QChar mark(CommandLine::unknown);
    const auto changed = [&] { return typed.endsWith(mark) ? typed : typed + mark; };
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
    if (keys.symbol == XKB_KEY_BackSpace && keys.plain())
        return typed.isEmpty() || typed.endsWith(mark) ? changed() : typed.chopped(1);
    if (const QString text = keys.text(); !text.isEmpty())
        return typed + text;
    static const QSet<xkb_keysym_t> elsewhere{XKB_KEY_NoSymbol, XKB_KEY_Print, XKB_KEY_Menu};
    return elsewhere.contains(keys.symbol) ? typed : changed();
}
