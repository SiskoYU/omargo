#include "apps.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QLocale>
#include <QMimeDatabase>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>

#include <algorithm>

#include "programfile.h"

namespace {

QStringList pathsIn(const char *variable, const QString &otherwise) {
    const QString value = qEnvironmentVariable(variable);
    return (value.isEmpty() ? otherwise : value).split(':', Qt::SkipEmptyParts);
}

QStringList desktops() { return pathsIn("XDG_CURRENT_DESKTOP", "Hyprland"); }

// Name[nl_NL], Name[nl], Name: the best one for the user's language first.
QStringList localeKeys() {
    const QString name = QLocale().name();
    return {name, name.section('_', 0, 0)};
}

// \s, \n, \t, \r and \\, which every value in the file may have.
QString unescaped(const QByteArray &raw) {
    if (!raw.contains('\\'))
        return QString::fromUtf8(raw);
    static const QHash<char, char> plain{{'s', ' '}, {'n', '\n'}, {'t', '\t'}, {'r', '\r'}, {'\\', '\\'}};
    QByteArray text;
    for (qsizetype i = 0; i < raw.size(); ++i) {
        if (raw[i] != '\\' || i + 1 >= raw.size() || !plain.contains(raw[i + 1])) {
            text += raw[i];
            continue;
        }
        text += plain.value(raw[++i]);
    }
    return QString::fromUtf8(text);
}

using Values = QHash<QByteArray, QByteArray>;

// The [Desktop Entry] part of a file. Only the names in the user's language are
// kept: some files have a hundred others.
Values valuesOf(const QString &path, const QStringList &locales) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    Values values;
    bool inside = false;
    const QByteArray text = file.readAll();
    for (qsizetype start = 0; start < text.size();) {
        qsizetype end = text.indexOf('\n', start);
        if (end < 0)
            end = text.size();
        const QByteArrayView line = QByteArrayView(text).sliced(start, end - start).trimmed();
        start = end + 1;
        if (line.isEmpty() || line[0] == '#')
            continue;
        if (line[0] == '[') {
            if (inside)
                break;
            inside = line == "[Desktop Entry]";
            continue;
        }
        const qsizetype equals = inside ? line.indexOf('=') : -1;
        if (equals < 0)
            continue;
        const QByteArrayView key = line.first(equals).trimmed();
        if (key.endsWith(']')) {
            const qsizetype open = key.indexOf('[');
            const QString locale = QString::fromLatin1(key.sliced(open + 1).chopped(1));
            if (!locales.contains(locale))
                continue;
        }
        if (!values.contains(key.toByteArray()))
            values.insert(key.toByteArray(), line.sliced(equals + 1).trimmed().toByteArray());
    }
    return values;
}

QString localized(const Values &values, const QByteArray &key, const QStringList &locales) {
    for (const QString &locale : locales)
        if (const auto found = values.constFind(key + '[' + locale.toLatin1() + ']'); found != values.constEnd())
            return unescaped(*found);
    return unescaped(values.value(key));
}

QStringList listed(const QString &value) { return value.split(';', Qt::SkipEmptyParts); }

bool isThere(const QString &program) {
    if (program.startsWith('/'))
        return QFileInfo(program).isExecutable();
    return !QStandardPaths::findExecutable(program).isEmpty();
}

// The words of an Exec line: quotes and backslashes as the Desktop Entry
// Specification has them, without the places where a file would go.
QStringList wordsOf(const QString &command) {
    QStringList words;
    QString word;
    bool quoted = false, any = false;
    for (qsizetype i = 0; i < command.size(); ++i) {
        const QChar c = command[i];
        if (quoted && c == '\\' && i + 1 < command.size()) {
            word += command[++i];
        } else if (c == '"') {
            quoted = !quoted;
            any = true;
        } else if (c == '%' && i + 1 < command.size()) {
            if (command[++i] == '%')
                word += '%';
        } else if (c.isSpace() && !quoted) {
            if (!word.isEmpty() || any)
                words << word;
            word.clear();
            any = false;
        } else {
            word += c;
        }
    }
    if (!word.isEmpty() || any)
        words << word;
    return words;
}

QString withoutAccents(const QString &text) {
    QString plain;
    for (const QChar c : text.normalized(QString::NormalizationForm_KD))
        if (!c.isMark())
            plain += c;
    return plain.toLower();
}

QStringList wordsIn(const QString &name) {
    static const QRegularExpression between("[^\\p{L}\\p{N}+#]+");
    return withoutAccents(name).split(between, Qt::SkipEmptyParts);
}

// "Visual Studio Code", "visual-studio-code" and "VisualStudioCode" are one.
QString evened(const QString &name) { return wordsIn(name).join(QString()); }

QString baseOf(const QString &id) { return id.endsWith(".desktop") ? id.chopped(8) : id; }

// What people say for a kind of app, or for an app that has another name.
struct Alias {
    const char *said;
    const char *mimeType; // The app the user chose for this comes first…
    const char *category; // …then the only one of this kind…
    const char *names; // …then the first of these that is there.
    const char *itself = ""; // The app that really is called this comes before all of them.
};

const Alias aliases[] = {
    {"browser|web browser|webbrowser|internet browser|internet|web", "x-scheme-handler/https", "WebBrowser", ""},
    {"terminal|console|command line|opdrachtregel|opdrachtprompt", "", "TerminalEmulator", "terminal"},
    {"files|file manager|file browser|file explorer|explorer|finder|bestanden|bestandsbeheer|bestandsbeheerder|verkenner|mappen",
     "inode/directory", "FileManager", "files|nautilus|dolphin"},
    {"calculator|calc|rekenmachine|zakrekenmachine", "", "Calculator", "calculator"},
    {"text editor|editor|notepad|teksteditor|tekstbewerker|kladblok", "text/plain", "TextEditor", "text editor"},
    {"mail|email|e mail|mail app|mailprogramma|post", "x-scheme-handler/mailto", "Email", ""},
    {"calendar|agenda|kalender", "text/calendar", "Calendar", ""},
    {"vs code|vscode|visual studio code|visual studio|code editor", "", "", "visual studio code|code oss|vscodium|codium|code"},
    {"chrome|google chrome", "", "", "google chrome|chromium"},
    {"whatsapp web", "", "", "whatsapp"},
    {"system monitor|activity monitor|task manager|taakbeheer|systeemmonitor", "", "Monitor", "btop|activity"},
    {"camera|webcam", "", "", "camera|cheese|snapshot"},
    // What people call them whichever they have, and what a speech model makes of that.
    {"excel|microsoft excel|ms excel|exel|xcel|xl", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet", "",
     "libreoffice calc|onlyoffice|onlyoffice desktop editors|wps spreadsheets|gnumeric", "microsoft excel|excel"},
    {"word|microsoft word|ms word", "application/vnd.openxmlformats-officedocument.wordprocessingml.document", "",
     "libreoffice writer|onlyoffice|onlyoffice desktop editors|wps writer|abiword", "microsoft word|word"},
    {"powerpoint|power point|microsoft powerpoint|ms powerpoint", "application/vnd.openxmlformats-officedocument.presentationml.presentation", "",
     "libreoffice impress|onlyoffice|onlyoffice desktop editors|wps presentation", "microsoft powerpoint|powerpoint"},
};

// Words that fit half the apps there are: "open image" isn't Disk Image Writer.
bool isGeneral(const QString &word) {
    static const QSet<QString> words{
        "app", "image", "images", "document", "documents", "disk", "disks", "file", "text", "video", "videos", "music", "photo", "photos",
        "picture", "pictures", "system", "manager", "viewer", "editor", "player", "desktop", "data", "report", "test", "window", "menu",
        "game", "games", "settings", "configuration", "tool", "tools", "utility", "studio", "importer", "writer", "monitor", "print",
        "printer", "network", "screen", "server", "client", "web", "home", "new", "for", "and", "the", "to", "of", "open", "code", "map",
        "project", "archive", "note", "notes", "message", "messages", "mail", "bestand", "document", "afbeelding", "foto", "muziek",
        "beheer", "beheerder", "scherm", "tekst", "netwerk"};
    return word.size() < 3 || words.contains(word);
}

// A name for a site without https in front: only the endings people know, and
// none that is also the ending of a file, like .md, .sh, .py or .zip.
bool isKnownEnding(const QString &ending) {
    static const QSet<QString> endings{
        "com", "org", "net", "edu", "gov", "int", "info", "biz", "io", "dev", "app", "ai", "co", "me", "tv", "gg", "fm", "xyz", "online",
        "site", "shop", "store", "blog", "cloud", "tech", "news", "wiki", "social", "chat", "page", "nl", "be", "de", "fr", "uk", "eu",
        "es", "it", "pt", "at", "ch", "lu", "ie", "dk", "se", "no", "fi", "is", "cz", "sk", "hu", "ro", "bg", "gr", "tr", "ua", "ru", "lt",
        "lv", "ee", "si", "hr", "rs", "us", "ca", "mx", "br", "ar", "cl", "au", "nz", "jp", "kr", "cn", "tw", "hk", "sg", "in", "id", "th",
        "vn", "il", "ae", "sa", "za", "amsterdam", "frl", "vlaanderen", "brussels", "berlin", "london"};
    return endings.contains(ending);
}

// Whether opening this file would start it, whatever it is called.
bool runs(const QFileInfo &file) {
    if (isProgramFile(file.fileName()))
        return true;
    const QMimeType type = QMimeDatabase().mimeTypeForFile(file);
    static const QStringList programs{
        "application/x-executable", "application/x-sharedlib", "application/x-desktop", "application/x-ms-dos-executable",
        "application/x-msdownload", "application/vnd.microsoft.portable-executable", "application/x-msi", "application/java-archive",
        "application/x-java-archive", "application/x-java-jnlp-file", "application/vnd.debian.binary-package", "application/x-rpm",
        "application/vnd.flatpak", "application/vnd.flatpak.ref", "application/vnd.flatpak.repo", "application/vnd.snap",
        "application/vnd.appimage", "application/x-iso9660-appimage", "application/vnd.android.package-archive"};
    for (const QString &program : programs)
        if (type.inherits(program))
            return true;
    if (!file.isExecutable())
        return false;
    // A disk from another system marks every file as a program. A picture on it
    // is still a picture.
    static const QRegularExpression harmless("^(image|audio|video|font)/|^application/(pdf|epub|vnd\\.(oasis|openxmlformats|ms-)|msword|zip)");
    return !harmless.match(type.name()).hasMatch();
}

bool fail(QString *error, const QString &reason) {
    if (error)
        *error = reason;
    return false;
}

bool start(const QStringList &command, const QString &name, QString *error) {
    QProcess process;
    process.setProgram(command.first());
    process.setArguments(command.mid(1));
    process.setWorkingDirectory(QDir::homePath());
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    // Omarchy's own launcher keeps this one to itself as well.
    environment.remove("MALLOC_CONF");
    process.setProcessEnvironment(environment);
    process.setStandardInputFile(QProcess::nullDevice());
    process.setStandardOutputFile(QProcess::nullDevice());
    process.setStandardErrorFile(QProcess::nullDevice());
    return process.startDetached() || fail(error, Apps::tr("%1 couldn't be opened. Try again, or open it yourself.").arg(name));
}

// Puts the app in a scope of its own, so that it doesn't end with Omargo.
QStringList scoped(const QStringList &command) {
    const QString scope = QStandardPaths::findExecutable("uwsm-app");
    return scope.isEmpty() ? command : QStringList{scope, "--"} + command;
}

} // namespace

Apps::Apps(const QStringList &directories, QObject *parent) : QObject(parent), m_directories(directories) {
    if (!m_directories.isEmpty())
        return;
    QStringList data = pathsIn("XDG_DATA_HOME", QDir::homePath() + "/.local/share");
    data += pathsIn("XDG_DATA_DIRS", "/usr/local/share:/usr/share");
    for (const QString &directory : std::as_const(data))
        m_directories << QDir::cleanPath(directory + "/applications");
    m_directories.removeDuplicates();
}

// Adding, removing or replacing a file changes the time of its folder.
QByteArray Apps::stamp() const {
    QByteArray stamp = QLocale().name().toLatin1();
    for (const QString &folder : m_folders.isEmpty() ? m_directories : m_folders)
        stamp += ' ' + QByteArray::number(QFileInfo(folder).lastModified().toMSecsSinceEpoch());
    return stamp;
}

const QList<App> &Apps::all() {
    if (m_stamp.isEmpty() || stamp() != m_stamp)
        readAll();
    return m_apps;
}

void Apps::readAll() {
    m_apps.clear();
    m_entries.clear();
    m_folders = m_directories;
    const QStringList locales = localeKeys(), here = desktops();
    QSet<QString> seen;
    for (const QString &directory : std::as_const(m_directories)) {
        QStringList files;
        QDirIterator walk(directory, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        while (walk.hasNext()) {
            const QFileInfo file = walk.nextFileInfo();
            if (file.isDir())
                m_folders << file.filePath();
            else if (file.fileName().endsWith(".desktop"))
                files << file.filePath();
        }
        files.sort();
        for (const QString &path : std::as_const(files)) {
            // "kde/thing.desktop" is known as "kde-thing.desktop", and the first
            // folder that has it decides, also when it says "not here".
            const QString id = path.mid(directory.size() + 1).replace('/', '-');
            if (seen.contains(id))
                continue;
            seen << id;
            const Values values = valuesOf(path, locales);
            const auto yes = [&](const char *key) { return values.value(key) == "true"; };
            const auto lists = [&](const char *key) {
                const QStringList list = listed(QString::fromUtf8(values.value(key)));
                return std::any_of(list.begin(), list.end(), [&](const QString &name) { return here.contains(name, Qt::CaseInsensitive); });
            };
            const QString tried = unescaped(values.value("TryExec"));
            if (values.value("Type") != "Application" || values.value("Name").isEmpty() || yes("NoDisplay") || yes("Hidden")
                || (values.contains("OnlyShowIn") && !lists("OnlyShowIn")) || lists("NotShowIn") || (!tried.isEmpty() && !isThere(tried))
                || (values.value("Exec").isEmpty() && !yes("DBusActivatable")))
                continue;
            Entry entry;
            entry.command = unescaped(values.value("Exec"));
            entry.categories = listed(QString::fromUtf8(values.value("Categories")));
            entry.terminal = yes("Terminal");
            entry.app.terminal = entry.terminal || entry.categories.contains("TerminalEmulator");
            entry.app.id = id;
            entry.app.name = localized(values, "Name", locales);
            entry.app.plainName = unescaped(values.value("Name"));
            if (entry.app.plainName == entry.app.name)
                entry.app.plainName.clear();
            entry.app.genericName = localized(values, "GenericName", locales);
            entry.app.keywords = listed(localized(values, "Keywords", locales));
            entry.app.windowClass = unescaped(values.value("StartupWMClass"));
            if (entry.app.windowClass.isEmpty())
                entry.app.windowClass = baseOf(id);
            m_entries << entry;
        }
    }
    std::stable_sort(m_entries.begin(), m_entries.end(),
                     [](const Entry &a, const Entry &b) { return a.app.name.compare(b.app.name, Qt::CaseInsensitive) < 0; });
    for (const Entry &entry : std::as_const(m_entries))
        m_apps << entry.app;

    // The clock of a folder ticks once every few milliseconds. Right after a
    // change, a second one could look like no change at all, so look again.
    const QDateTime recent = QDateTime::currentDateTimeUtc().addMSecs(-100);
    const bool settled = std::none_of(m_folders.begin(), m_folders.end(),
                                      [&](const QString &folder) { return QFileInfo(folder).lastModified() > recent; });
    m_stamp = settled ? stamp() : QByteArray();
}

const Apps::Entry *Apps::entryOf(const QString &id) const {
    const auto found = std::find_if(m_entries.begin(), m_entries.end(), [&](const Entry &entry) { return entry.app.id == id; });
    return found == m_entries.end() ? nullptr : &*found;
}

// The one app these are, or nothing. The same app twice under one name, as a
// package and its older self, is still one.
App Apps::only(const QList<const Entry *> &entries) const {
    if (entries.isEmpty())
        return {};
    const auto program = [](const Entry *entry) { return QFileInfo(wordsOf(entry->command).value(0)).fileName(); };
    for (const Entry *entry : entries)
        if (entry->app.name != entries.first()->app.name || program(entry) != program(entries.first()))
            return {};
    return entries.first()->app;
}

// The default for a kind of file or address, from the same lists and in the
// same order as xdg-settings, which takes fifty milliseconds to say it.
App Apps::usedFor(const QString &mimeType) const {
    const QStringList folders = pathsIn("XDG_CONFIG_HOME", QDir::homePath() + "/.config") + pathsIn("XDG_CONFIG_DIRS", "/etc/xdg") + m_directories;
    for (const QString &folder : folders) {
        QStringList names;
        const QStringList here = desktops();
        for (const QString &desktop : here)
            names << desktop.toLower() + "-mimeapps.list";
        names << "mimeapps.list";
        for (const QString &name : std::as_const(names)) {
            QFile file(folder + '/' + name);
            if (!file.open(QIODevice::ReadOnly))
                continue;
            bool inside = false;
            const QStringList lines = QString::fromUtf8(file.readAll()).split('\n');
            for (const QString &line : lines) {
                if (line.startsWith('['))
                    inside = line.trimmed() == "[Default Applications]";
                if (!inside || line.section('=', 0, 0).trimmed() != mimeType)
                    continue;
                const QStringList ids = listed(line.section('=', 1).trimmed());
                // Omarchy puts an entry of its own here that passes on to the
                // real one, which is further down.
                for (const QString &id : ids)
                    if (const Entry *entry = id.startsWith("omarchy-") ? nullptr : entryOf(id))
                        return entry->app;
            }
        }
    }
    return {};
}

App Apps::find(const QString &name) {
    all();
    if (const Entry *entry = entryOf(name))
        return entry->app;
    static const QRegularExpression article("^(the|my|a|an|de|het|een|mijn)\\s+", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression kind("\\s+(app|application|program|programma|applicatie)$", QRegularExpression::CaseInsensitiveOption);
    const QString said = name.simplified();
    // "The Unarchiver" is a name as well, so what was said is tried first.
    for (const QString &meant : QStringList{said, QString(said).remove(article).remove(kind)}) {
        const QString even = evened(meant);
        if (even.isEmpty())
            continue;
        const QStringList words = wordsIn(meant);
        const Alias *alias = nullptr;
        for (const Alias &one : aliases)
            if (QString::fromUtf8(one.said).split('|').contains(words.join(' ')))
                alias = &one;

        const auto matching = [this](auto fits) {
            QList<const Entry *> found;
            for (const Entry &entry : std::as_const(m_entries))
                if (fits(entry))
                    found << &entry;
            return found;
        };
        const auto named = [&](const QString &wanted) {
            return matching([&](const Entry &entry) { return evened(entry.app.name) == wanted || evened(entry.app.plainName) == wanted; });
        };
        // Omarchy has a "Browser" that only passes on to the real one, whose
        // name and windows are what the user sees.
        const QList<const Entry *> exact = named(even);
        const bool passesOn = exact.size() == 1 && exact.first()->app.id.startsWith("omarchy-");
        if (!exact.isEmpty() && !(passesOn && alias))
            return only(exact);

        const auto identified = matching([&](const Entry &entry) {
            const QString id = baseOf(entry.app.id);
            return evened(id) == even || evened(id.section('.', -1)) == even || evened(entry.app.windowClass) == even;
        });
        if (!identified.isEmpty() && !alias)
            return only(identified);

        if (alias) {
            for (const QString &own : QString::fromUtf8(alias->itself).split('|', Qt::SkipEmptyParts))
                if (const auto found = named(evened(own)); !found.isEmpty())
                    return only(found);
            if (*alias->mimeType)
                if (const App app = usedFor(alias->mimeType); app.isValid())
                    return app;
            if (*alias->category)
                if (const App app = only(matching([&](const Entry &entry) { return entry.categories.contains(alias->category); })); app.isValid())
                    return app;
            for (const QString &other : QString::fromUtf8(alias->names).split('|', Qt::SkipEmptyParts))
                if (const auto found = named(evened(other)); !found.isEmpty())
                    return only(found);
            if (!exact.isEmpty())
                return only(exact);
            if (!identified.isEmpty())
                return only(identified);
        }

        if (std::all_of(words.begin(), words.end(), isGeneral))
            continue;
        const auto within = matching([&](const Entry &entry) {
            for (const QString &title : {entry.app.name, entry.app.plainName}) {
                const QStringList there = wordsIn(title);
                if (std::all_of(words.begin(), words.end(), [&](const QString &word) { return there.contains(word); }))
                    return true;
            }
            return false;
        });
        if (!within.isEmpty())
            return only(within);
    }
    return {};
}

bool Apps::launch(const App &app, QString *error) {
    all();
    const Entry *entry = entryOf(app.id);
    if (!entry)
        return fail(error, tr("%1 isn't installed any more.").arg(app.name.isEmpty() ? app.id : app.name));
    if (entry->terminal) {
        // Omarchy's own way gives each terminal program a window of its own kind.
        QString terminal = QStandardPaths::findExecutable("omarchy-launch-tui");
        if (terminal.isEmpty())
            terminal = QStandardPaths::findExecutable("xdg-terminal-exec");
        const QStringList command = wordsOf(entry->command);
        if (!terminal.isEmpty() && !command.isEmpty())
            return start(QStringList{terminal} + command, app.name, error);
    }
    const QString launcher = QStandardPaths::findExecutable("gtk-launch");
    if (launcher.isEmpty())
        return fail(error, tr("%1 can't be started, because gtk-launch is missing. Install the gtk3 package.").arg(app.name));
    // With .desktop at the end, or an id like org.telegram.desktop is cut short.
    return start(scoped({launcher, "--", app.id}), app.name, error);
}

bool Apps::use(Tool tool, QString *error) {
    static const QHash<Tool, QList<QStringList>> known{
        {LockScreen, {{"omarchy-system-lock"}, {"loginctl", "lock-session"}}},
        {TakeScreenshot, {{"omarchy-capture-screenshot"}, {"hyprshot", "--mode", "region"}, {"grimblast", "copysave", "area"}}}};
    const QString name = tool == LockScreen ? tr("The lock screen") : tr("The screenshot tool");
    for (QStringList command : known.value(tool)) {
        command[0] = QStandardPaths::findExecutable(command[0]);
        if (!command[0].isEmpty())
            return start(scoped(command), name, error);
    }
    return fail(error, tr("Omargo knows no program on this PC that does that."));
}

QUrl Apps::address(const QString &text) {
    static const QRegularExpression odd("[\\s\\x{0}-\\x{1f}\\x{7f}<>\"\\\\^`{|}]");
    static const QRegularExpression scheme("^(https?)://[^/]", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression mail("^(mailto:)?[A-Za-z0-9._%+-]+@([A-Za-z0-9-]+\\.)+[A-Za-z]{2,}(\\?.*)?$",
                                         QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression bare("^(www\\.)?([\\p{L}\\p{N}]([\\p{L}\\p{N}-]*[\\p{L}\\p{N}])?\\.)+(\\p{L}{2,})(:\\d{1,5})?([/?#].*)?$",
                                         QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression local("^(localhost|\\d{1,3}(\\.\\d{1,3}){3})(:\\d{1,5})?([/?#].*)?$", QRegularExpression::CaseInsensitiveOption);
    const QString target = text.trimmed();
    if (target.isEmpty() || target.contains(odd))
        return {};
    QUrl url;
    if (scheme.match(target).hasMatch())
        url = QUrl(target, QUrl::StrictMode);
    else if (const auto match = mail.match(target); match.hasMatch())
        url = QUrl(match.hasCaptured(1) ? target : "mailto:" + target, QUrl::StrictMode);
    else if (local.match(target).hasMatch())
        url = QUrl("http://" + target, QUrl::StrictMode);
    else if (const auto match = bare.match(target); match.hasMatch() && (match.hasCaptured(1) || isKnownEnding(match.captured(4).toLower())))
        url = QUrl("https://" + target, QUrl::StrictMode);
    return url.isValid() && (url.scheme() == "mailto" || !url.host().isEmpty()) ? url : QUrl();
}

QString Apps::path(const QString &target) {
    QString path = target.trimmed();
    if (path.startsWith("file:", Qt::CaseInsensitive))
        path = QUrl(path).toLocalFile();
    if (path == "~" || path.startsWith("~/"))
        path = QDir::homePath() + path.mid(1);
    return path.isEmpty() || path.startsWith('/') ? path : QDir::homePath() + '/' + path;
}

bool Apps::isPlace(const QString &target) {
    return isAddress(target) || target == "~" || target.startsWith("~/") || target.startsWith('/') || target.startsWith("file:", Qt::CaseInsensitive);
}

QStringList Apps::ownFolders() {
    QStringList folders;
    for (const auto place : {QStandardPaths::DocumentsLocation, QStandardPaths::DownloadLocation, QStandardPaths::DesktopLocation,
                             QStandardPaths::PicturesLocation, QStandardPaths::MoviesLocation, QStandardPaths::MusicLocation})
        // One that isn't set up is the home folder itself.
        if (const QString folder = QStandardPaths::writableLocation(place); QDir(folder) != QDir::home() && !folders.contains(folder))
            folders << folder;
    return folders;
}

QStringList Apps::calledOtherwise() {
    QStringList names;
    for (const char *name : {"Excel", "Word", "PowerPoint"})
        if (find(name).isValid())
            names << name;
    return names;
}

QStringList Apps::called(const QString &name, const QStringList &folders) {
    // "Boodschappen lijst", "boodschappen-lijst" and "Boodschappenlijst.txt" are one name.
    const auto words = [](const QString &text) {
        QString plain;
        for (const QChar c : text.normalized(QString::NormalizationForm_KD).toLower())
            if (!c.isMark())
                plain += c.isLetterOrNumber() ? c : QChar(' ');
        return plain.split(' ', Qt::SkipEmptyParts);
    };
    const QStringList asked = words(name);
    const QString whole = asked.join(QString());
    if (whole.size() < 3)
        return {};
    // "Journal entry.xlsx" is no "entry.js".
    static const QStringList kinds{"pdf", "xls", "xlsx", "xlsm", "ods", "csv", "doc", "docx", "odt", "rtf", "txt", "md", "ppt", "pptx", "odp", "png", "jpg", "jpeg", "svg", "webp", "gif", "mp3", "mp4", "mkv", "zip", "html", "json"};
    const QString kind = QFileInfo(name.trimmed()).suffix().toLower();
    const bool hasKind = kinds.contains(kind);
    struct Found { int fits; QDateTime changed; QString path; };
    QList<Found> found;
    QElapsedTimer clock;
    clock.start();
    for (const QString &folder : folders) {
        QDirIterator walk(folder, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDirIterator::Subdirectories);
        while (walk.hasNext() && clock.elapsed() < 250) {
            const QFileInfo file = walk.nextFileInfo();
            // What programs put there by the thousands is nobody's document.
            if (file.filePath().contains("/node_modules/") || (hasKind && file.suffix().compare(kind, Qt::CaseInsensitive) != 0))
                continue;
            const QStringList full = words(file.fileName()), base = words(file.isDir() ? file.fileName() : file.completeBaseName());
            const QString joined = base.join(QString());
            const int fits = joined == whole || full.join(QString()) == whole ? 3
                : std::all_of(asked.begin(), asked.end(), [&](const QString &word) { return full.contains(word); }) ? 2
                : (whole.size() > 4 && joined.contains(whole)) || (joined.size() > 4 && whole.contains(joined)) ? 1 : 0;
            if (fits)
                found << Found{fits, file.lastModified(), file.filePath()};
        }
    }
    std::sort(found.begin(), found.end(), [](const Found &a, const Found &b) { return a.fits != b.fits ? a.fits > b.fits : a.changed > b.changed; });
    QStringList paths;
    for (const Found &one : std::as_const(found))
        if (one.fits == found.first().fits)
            paths << one.path;
    return paths;
}

bool Apps::open(const QString &target, QString *error) {
    const QString opener = QStandardPaths::findExecutable("xdg-open");
    if (opener.isEmpty())
        return fail(error, tr("This can't be opened, because xdg-open is missing. Install the xdg-utils package."));
    if (const QUrl url = address(target); !url.isEmpty())
        return start(scoped({opener, url.toString(QUrl::FullyEncoded)}), url.host().isEmpty() ? url.path() : url.host(), error);

    static const QRegularExpression scheme("^[A-Za-z][A-Za-z0-9+.-]*:");
    const QString path = Apps::path(target);
    if (path.isEmpty())
        return fail(error, tr("There is nothing to open."));
    if (scheme.match(target.trimmed()).hasMatch() && !target.trimmed().startsWith("file:", Qt::CaseInsensitive) && !QFileInfo::exists(path))
        return fail(error, tr("Omargo only opens web addresses, files and folders."));

    // A link is judged by what it leads to, and by its own name as well.
    const QFileInfo named(path), file(named.canonicalFilePath());
    if (path.contains(QChar(0)) || file.filePath().isEmpty())
        return fail(error, tr("%1 isn't there.").arg(named.fileName()));
    if (!file.isDir() && !file.isFile())
        return fail(error, tr("Omargo only opens web addresses, files and folders."));
    if (file.isFile() && (isProgramFile(named.fileName()) || runs(file)))
        return fail(error, tr("%1 can run as a program, so Omargo leaves it to you.").arg(named.fileName()));
    return start(scoped({opener, file.filePath()}), named.fileName(), error);
}
