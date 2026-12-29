#include "commandline.h"

#include <QDir>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>

#include <algorithm>

namespace {

// Stands for whatever an expansion turns into.
constexpr QChar expansion(0xFFFC);

struct Word {
    QString text;
    bool quoted = false;
    bool expands = false; // Has something in it only the shell knows.
    bool pattern = false; // An unquoted *, ? or [, or a {list}.
    bool process = false; // <(…) or >(…)
};

struct Redirect {
    QString kind; // <, <<, <<<, >, >>…
    Word target;
};

struct Command {
    QList<Word> words;
    QList<Redirect> redirects;
    bool piped = false; // Reads what the command before it writes.
};

struct Line {
    QList<Command> commands;
    QStringList inside; // $(…), `…`, <(…): command lines of their own.
    bool history = false; // !! and the like.
    bool open = false;
};

bool isBlank(QChar c) { return c == ' ' || c == '\t'; }

qsizetype closingQuote(const QString &text, qsizetype i) {
    const qsizetype end = text.indexOf('\'', i);
    return end < 0 ? text.size() : end;
}

constexpr qsizetype longestLine = 20000;

// The matching end of a "(", a "{" or a quote that was just passed, or the end
// of the text. Between double quotes an apostrophe is only that, and in ${…} a
// bracket is.
qsizetype closing(const QString &text, qsizetype i, QChar end = ')', bool quoted = false) {
    for (; i < text.size() && text[i] != end; ++i) {
        const QChar c = text[i];
        if (c == '\\')
            ++i;
        else if (c == '\'' && end != '"' && !quoted)
            i = closingQuote(text, i + 1);
        else if (c == '"')
            i = closing(text, i + 1, c);
        else if (c == '$' && i + 1 < text.size() && text[i + 1] == '{')
            i = closing(text, i + 2, '}', quoted || end == '"');
        else if (c == '(' && (end == ')' || text[i - 1] == '$'))
            i = closing(text, i + 1);
    }
    return qMin(i, text.size());
}

class Lexer {
public:
    explicit Lexer(const QString &text, int depth = 0) : m_text(text), m_depth(depth) {}

    Line read() {
        while (m_at < m_text.size())
            step();
        const bool open = m_line.open;
        endCommand(false);
        m_line.open = open;
        return m_line;
    }

private:
    QChar next(qsizetype ahead = 1) const { return m_at + ahead < m_text.size() ? m_text[m_at + ahead] : QChar(); }

    void endWord() {
        if (!m_inWord)
            return;
        if (m_redirect.isEmpty()) {
            m_command.words << m_word;
        } else {
            m_command.redirects << Redirect{m_redirect, m_word};
            m_redirect.clear();
        }
        m_word = {};
        m_inWord = false;
    }

    void endCommand(bool pipe) {
        endWord();
        if (!m_redirect.isEmpty())
            m_command.redirects << Redirect{m_redirect, {}};
        m_redirect.clear();
        if (!m_command.words.isEmpty() || !m_command.redirects.isEmpty())
            m_line.commands << m_command;
        m_command = {};
        m_command.piped = pipe;
        m_line.open = pipe;
    }

    void add(QChar c) {
        m_word.text += c;
        m_inWord = true;
        m_line.open = false;
    }

    void inside(const QString &text) {
        // Where these end depends on a ")" that closes nothing.
        static const QRegularExpression unclear("(^|[\\s;|&(])(#|case\\s)");
        // In a text, such as "Fix #12", they are only words.
        static const QRegularExpression fixed("\\\\.|'[^']*'|\"(\\\\.|[^\"\\\\])*\"|<<-?\\s*'?(\\w+)'?\\n([^()]|\\([^()]*\\))*?\\n\\s*\\2(?=\\n|$)");
        m_line.history |= unclear.match(QString(text).replace(fixed, "_")).hasMatch();
        m_line.inside << text;
        m_word.expands = true;
        add(expansion);
    }

    // $name, ${…}, $(…), $'…'. Leaves the position on its last character.
    void dollar(bool quoted) {
        const QChar c = next();
        if (c == '(') {
            const qsizetype end = closing(m_text, m_at + 2);
            inside(m_text.mid(m_at + 2, end - m_at - 2));
            m_at = end;
        } else if (c == '{') {
            const qsizetype end = closing(m_text, m_at + 2, '}', quoted);
            const QString name = m_text.mid(m_at + 2, end - m_at - 2);
            static const QRegularExpression escaped("\\\\.");
            const QString bare = QString(name).remove(escaped);
            // ${x:-$(…)}. Refused is what nobody can read: one inside the other
            // without end, or with an end that depends on which quote counts.
            if (m_depth > 8 || end >= m_text.size() || (quoted && bare.contains('\'') && bare.contains('"'))) {
                inside(QStringLiteral("!!"));
            } else if (name.contains('$') || name.contains('`')) {
                for (const QString &code : Lexer(quoted ? QString(name).remove('\'') : name, m_depth + 1).read().inside)
                    inside(code);
            }
            variable(name);
            m_at = end;
        } else if (c == '\'' && !quoted) {
            ansi();
        } else if (c == '"' && !quoted) {
            // $"…" is a translated string: the quotes follow by themselves.
        } else if (c.isLetterOrNumber() || QStringLiteral("_@*#?$!-").contains(c)) {
            qsizetype end = m_at + 1;
            if (c.isLetter() || c == '_')
                while (end + 1 < m_text.size() && (m_text[end + 1].isLetterOrNumber() || m_text[end + 1] == '_'))
                    ++end;
            variable(m_text.mid(m_at + 1, end - m_at));
            m_at = end;
        } else {
            add('$');
        }
    }

    // A few variables say nothing but where a file is.
    void variable(const QString &name) {
        static const QSet<QString> places{"HOME", "PWD", "OLDPWD", "USER", "TMPDIR", "XDG_CONFIG_HOME", "XDG_DATA_HOME",
                                          "XDG_CACHE_HOME", "XDG_RUNTIME_DIR"};
        if (places.contains(name)) {
            for (const QChar c : '$' + name)
                add(c);
            return;
        }
        m_word.expands = true;
        add(expansion);
    }

    // $'\x73udo'
    void ansi() {
        static const QHash<QChar, QChar> plain{{'n', '\n'}, {'t', '\t'}, {'r', '\r'}, {'a', '\a'}, {'b', '\b'}, {'e', QChar(27)}};
        m_word.quoted = m_inWord = true;
        m_at += 2;
        for (; m_at < m_text.size() && m_text[m_at] != '\''; ++m_at) {
            if (m_text[m_at] != '\\' || m_at + 1 >= m_text.size()) {
                add(m_text[m_at]);
                continue;
            }
            const QChar c = m_text[++m_at];
            const bool octal = c >= '0' && c <= '7';
            const int digits = c == 'x' ? 2 : c == 'u' ? 4 : c == 'U' ? 8 : octal ? 3 : 0;
            if (!digits) {
                add(plain.value(c, c));
                continue;
            }
            QString number;
            for (qsizetype at = octal ? m_at : m_at + 1; at < m_text.size() && number.size() < digits; ++at) {
                bool ok = false;
                m_text.mid(at, 1).toInt(&ok, octal ? 8 : 16);
                if (!ok)
                    break;
                number += m_text[at];
            }
            const char32_t code = number.toUInt(nullptr, octal ? 8 : 16);
            for (const QChar unit : QString::fromUcs4(&code, 1))
                add(unit);
            m_at += number.size() - (octal ? 1 : 0);
        }
    }

    void doubleQuotes() {
        m_word.quoted = m_inWord = true;
        for (++m_at; m_at < m_text.size() && m_text[m_at] != '"'; ++m_at) {
            const QChar c = m_text[m_at];
            if (c == '\\' && QStringLiteral("$`\"\\\n").contains(next())) {
                if (next() != '\n')
                    add(next());
                ++m_at;
            } else if (c == '$') {
                dollar(true);
            } else if (c == '`') {
                backticks();
            } else {
                history();
                add(c);
            }
        }
        m_line.open = m_at >= m_text.size();
    }

    void backticks() {
        qsizetype end = m_at + 1;
        while (end < m_text.size() && m_text[end] != '`')
            end += m_text[end] == '\\' ? 2 : 1;
        end = qMin(end, m_text.size());
        inside(m_text.mid(m_at + 1, end - m_at - 1).replace("\\`", "`"));
        m_at = end;
    }

    // "!!" and "!su" stand for something typed before, which nobody sees here.
    void history() {
        if (m_text[m_at] != '!' || (m_at > 0 && (m_text[m_at - 1] == '[' || m_text[m_at - 1] == '{')))
            return;
        const QChar c = next();
        m_line.history |= c.isLetterOrNumber() || (!c.isNull() && QStringLiteral("!-?$*^#").contains(c));
    }

    void step() {
        const QChar c = m_text[m_at];
        m_comment = c != '\n' && (m_comment || (c == '#' && !m_inWord));
        if (m_comment && (c == '\\' || c == '\'' || c == '"')) {
            // Nothing opens in a comment. What it says is looked at all the
            // same, without its quotes: not every shell has comments on a typed
            // line.
            m_inWord = true;
        } else if (m_comment && (c == '`' || ((c == '$' || c == '<' || c == '>') && (next() == '(' || next() == '\'')))) {
            // The same goes for these: what follows is read as a command of its
            // own, up to the end of the line.
            endCommand(false);
        } else if (c == '\\') {
            if (m_at + 1 >= m_text.size()) {
                m_line.open = true;
                ++m_at;
                return;
            }
            if (next() != '\n') {
                m_word.quoted = true;
                add(next());
            }
            m_line.open = next() == '\n' && m_at + 2 >= m_text.size();
            m_at += 2;
            return;
        } else if (c == '\'') {
            m_word.quoted = m_inWord = true;
            for (++m_at; m_at < m_text.size() && m_text[m_at] != '\''; ++m_at)
                add(m_text[m_at]);
            m_line.open = m_at >= m_text.size();
        } else if (c == '"') {
            doubleQuotes();
        } else if (c == '$' && !(m_comment && next() == '{')) {
            dollar(false);
        } else if (c == '`') {
            backticks();
        } else if (isBlank(c)) {
            endWord();
        } else if (c == '\n' || c == ';') {
            endCommand(false);
        } else if (c == '|') {
            // "|&" pipes as well, "||" doesn't.
            const bool either = next() == '|';
            m_at += either || next() == '&';
            endCommand(!either);
            m_line.open = true;
        } else if (c == '&') {
            if (next() == '>') {
                ++m_at;
                redirect();
            } else {
                const bool both = next() == '&';
                m_at += both;
                endCommand(false);
                m_line.open = both;
            }
        } else if (c == '(' || c == ')') {
            // A group, a function, or what fish calls $(…). Either way,
            // commands start here.
            endCommand(false);
        } else if ((c == '<' || c == '>') && next() == '(') {
            endWord();
            const qsizetype end = closing(m_text, m_at + 2);
            inside(m_text.mid(m_at + 2, end - m_at - 2));
            m_word.process = true;
            m_at = end;
        } else if (c == '<' || c == '>') {
            redirect();
        } else {
            history();
            if (c == '*' || c == '?' || c == '[' || (c == '{' && !next().isSpace() && !next().isNull()))
                m_word.pattern = true;
            add(c);
        }
        ++m_at;
    }

    void redirect() {
        // "2>": the number is no argument.
        if (m_inWord && !m_word.quoted
            && std::all_of(m_word.text.cbegin(), m_word.text.cend(), [](QChar c) { return c.isDigit(); })) {
            m_word = {};
            m_inWord = false;
        }
        endWord();
        m_redirect = m_text[m_at];
        while (next() == '<' || next() == '>' || next() == '&' || (next() == '|' && m_text[m_at] == '>') || next() == '-') {
            m_redirect += next();
            ++m_at;
        }
    }

    const QString m_text;
    const int m_depth;
    qsizetype m_at = 0;
    Line m_line;
    Command m_command;
    Word m_word;
    QString m_redirect;
    bool m_inWord = false;
    bool m_comment = false;
};

QString nameOf(const QString &word) { return word.section('/', -1); }

const QSet<QString> &shells() {
    static const QSet<QString> names{"sh", "bash", "zsh", "dash", "ksh", "mksh", "fish", "nu", "csh", "tcsh", "ash", "rbash",
                                     "elvish", "xonsh", "pwsh", "eval", "source", "."};
    return names;
}

bool isInterpreter(const QString &name) {
    static const QRegularExpression names("^(python[0-9.]*|pypy[0-9.]*|ipython|perl[0-9.]*|ruby|node|nodejs|deno|bun|php|lua[0-9.]*"
                                          "|luajit|tclsh|Rscript|julia|osascript|ghci|irb)$");
    return names.match(name).hasMatch();
}

// Runs a command that follows it as its arguments.
bool isRunner(const QString &name) {
    static const QSet<QString> names{
        "env", "command", "exec", "builtin", "nohup", "time", "nice", "ionice", "chrt", "taskset", "setsid", "stdbuf", "unbuffer",
        "timeout", "watch", "xargs", "parallel", "busybox", "toybox", "strace", "ltrace", "flock", "uwsm-app", "uwsm",
        "systemd-run", "systemd-inhibit", "dbus-run-session", "firejail", "bwrap", "proot", "fakeroot", "faketime", "ssh", "tmux",
        "screen", "zellij", "hyprctl", "foot", "footclient", "kitty", "alacritty", "ghostty", "wezterm", "konsole", "xterm",
        "xdg-terminal-exec", "omarchy-launch-tui", "omarchy-launch-terminal", "coproc", "entr", "distrobox", "toolbox", "nix-shell",
        "mise", "npx", "bunx", "uvx", "find", "fd", "ld.so", "ld-linux-x86-64.so.2"};
    return names.contains(name);
}

// Keeps a command for later, or runs one written as a single argument.
bool isKeeper(const QString &name) {
    static const QSet<QString> names{"alias", "abbr", "trap", "bind", "complete", "function", "export", "declare", "typeset", "local",
                                     "readonly", "script", "gdb", "vim", "vi", "nvim", "emacs", "awk", "gawk", "sed", "tar", "make"};
    return names.contains(name);
}

// Gets more rights wherever it stands in a line: "xargs sudo".
bool escalates(const QString &name) {
    static const QSet<QString> names{"sudo", "su", "doas", "pkexec", "run0", "sudoedit", "sudo-rs", "su-rs", "gosu", "kdesu", "kdesudo",
                                     "gksu", "gksudo", "lxqt-sudo"};
    return names.contains(name);
}

bool givesRights(const QString &name) {
    static const QSet<QString> names{"sux", "sudo.ws", "please", "calife", "visudo", "vipw", "passwd", "chpasswd", "useradd",
                                     "userdel", "usermod", "groupmod", "gpasswd", "newgrp", "setcap", "chroot", "nsenter", "machinectl"};
    return escalates(name) || names.contains(name);
}

// Only talks about the commands it is given.
bool isTalk(const QString &name) {
    static const QSet<QString> names{"man", "which", "type", "whereis", "whatis", "info", "tldr", "apropos", "help", "echo", "printf",
                                     "grep", "rg", "pacman", "yay", "paru", "git", "cat", "less", "ls", "cd", "omarchy-menu"};
    return names.contains(name);
}

// A disk, or anything else in /dev that isn't a harmless one.
bool isDevice(const QString &path) {
    if (!path.contains("/dev"))
        return false;
    static const QSet<QString> harmless{"null", "zero", "stdin", "stdout", "stderr", "tty", "full", "random", "urandom", "ptmx"};
    const QString clean = QDir::cleanPath(path);
    if (clean != "/dev" && !clean.startsWith("/dev/"))
        return false;
    const QString device = clean.mid(5);
    return !harmless.contains(device) && !device.startsWith("shm/") && !device.startsWith("fd/") && !device.startsWith("pts/")
        && !device.startsWith("tcp/") && !device.startsWith("udp/");
}

// -r, -rf, -Rv, --recursive, and any shorter spelling getopt takes for it.
bool hasFlag(const QList<Word> &words, const QString &letters, const QStringList &names) {
    for (qsizetype i = 1; i < words.size(); ++i) {
        const QString &text = words[i].text;
        if (text == "--")
            return false;
        if (text.startsWith("--") && text.size() > 2) {
            const QString given = text.mid(2).section('=', 0, 0);
            if (std::any_of(names.begin(), names.end(), [&](const QString &name) { return name.startsWith(given); }))
                return true;
        } else if (text.startsWith('-')) {
            if (std::any_of(letters.begin(), letters.end(), [&](QChar letter) { return text.contains(letter); }))
                return true;
        }
    }
    return false;
}

bool hasWord(const QList<Word> &words, const QStringList &wanted) {
    return std::any_of(words.begin() + 1, words.end(), [&](const Word &word) { return wanted.contains(word.text); });
}

// For code in another language, and for text a shell is going to read in a way
// that isn't followed here.
CommandLine::Problem scan(const QString &text) {
    static const QRegularExpression rights("\\b(sudo|doas|pkexec|run0)\\b");
    static const QRegularExpression destroys("\\brm\\s+(-\\S+\\s+)*-\\w*[rRf]|\\bmkfs|\\brmtree\\b|\\bunlink\\b|\\bwipefs\\b|\\brmdirSync\\b"
                                             "|\\brmSync\\b|\\brimraf\\b|/dev/(sd|nvme|vd|hd|mmcblk|dm-|mapper|disk)|\\brm_rf\\b");
    // It starts another program from its own language, where its name can be
    // put together in any way.
    static const QRegularExpression starts("\\b(os\\.system|os\\.exec\\w*|os\\.spawn\\w*|subprocess|popen|child_process|pty\\.spawn|execSync|spawnSync"
                                           "|qx|Process\\.(spawn|run)|Deno\\.Command|shell_exec|passthru|proc_open)\\b|\\b(system|exec|eval)\\s*\\(",
                                           QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression hides("\\b(b64decode|base64|fromhex|unhexlify|fromCharCode|atob)\\b|\\bchr\\s*\\(|\\\\x[0-9a-fA-F]{2}");
    if (rights.match(text).hasMatch())
        return CommandLine::Rights;
    if (destroys.match(text).hasMatch())
        return CommandLine::Destroys;
    return hides.match(text).hasMatch() || starts.match(text).hasMatch() ? CommandLine::Hides : CommandLine::None;
}

// Commands can be inside commands inside commands. A line that needs more work
// than this is made to be slow, or to be unreadable.
struct Effort {
    int depth = 0;
    int *left = nullptr;

    Effort deeper() const { return {depth + 1, left}; }
    bool isSpent(qsizetype cost) const { return depth > 8 || (*left -= int(cost)) < 0; }
};

CommandLine::Problem checkLine(const QString &text, Effort effort);

CommandLine::Problem checkRedirects(const Command &command) {
    for (const Redirect &redirect : command.redirects) {
        if (!redirect.kind.contains('>'))
            continue;
        if (isDevice(redirect.target.text))
            return CommandLine::Destroys;
        if (redirect.target.text.startsWith(expansion))
            return CommandLine::Hides;
    }
    return CommandLine::None;
}

// A command, once everything in front of its name is gone.
CommandLine::Problem checkCommand(QList<Word> words, const Command &whole, bool downloaded, Effort effort) {
    static const QSet<QString> keywords{"if", "then", "elif", "else", "fi", "do", "done", "while", "until", "{", "}", "!", "time",
                                        "[[", "]]", "begin", "end", "and", "or", "not"};
    static const QRegularExpression assignment("^[A-Za-z_][A-Za-z0-9_]*(\\[[^]]*\\])?\\+?=");
    if (effort.isSpent(1 + words.size()) || words.size() > 400)
        return CommandLine::Hides;
    while (!words.isEmpty()) {
        const Word &first = words.first();
        if (const auto assigned = assignment.match(first.text); assigned.hasMatch()) {
            // x="rm -rf ~", to be run as $x later on.
            const QString value = first.text.mid(assigned.capturedLength());
            if (value.contains(' ') || value.contains('\n'))
                if (const auto problem = checkLine(value, effort.deeper()); problem != CommandLine::None)
                    return problem;
        } else if (first.quoted || !keywords.contains(first.text)) {
            break;
        }
        const bool time = first.text == "time";
        words.removeFirst();
        while (time && !words.isEmpty() && words.first().text.startsWith('-'))
            words.removeFirst();
    }
    if (words.isEmpty())
        return CommandLine::None;

    const Word &first = words.first();
    const bool list = first.text.startsWith('{') && first.text.contains(',');
    const bool test = first.text == "[";
    if (first.expands || first.process || (first.pattern && !test) || list || first.text.contains(QChar(CommandLine::unknown)))
        return CommandLine::Hides;
    const QString name = nameOf(first.text);
    if (name == "for" || name == "case" || name == "select")
        return CommandLine::None;

    if (givesRights(name))
        return CommandLine::Rights;
    if (!isTalk(name))
        for (const Word &word : std::as_const(words))
            if (escalates(nameOf(word.text)) && (!word.quoted || isRunner(name) || shells().contains(name)))
                return CommandLine::Rights;

    const auto device = [](const Word &word) { return isDevice(word.text.section('=', -1)); };
    const bool ontoDevice = std::any_of(words.begin() + 1, words.end(), device);
    static const QSet<QString> wipes{"mke2fs", "mkswap", "wipefs", "fdisk", "sfdisk", "cfdisk", "gdisk", "sgdisk", "cgdisk", "parted",
                                     "blkdiscard", "shred", "srm", "wipe", "cryptsetup", "badblocks", "rimraf", "zpool", "lvremove",
                                     "vgremove", "pvremove", "omarchy-system-factory-reset"};
    static const QSet<QString> writes{"dd", "cp", "mv", "tee", "install", "ln", "truncate", "cat", "hdparm", "nvme", "tar", "rsync"};
    if (wipes.contains(name) || name.startsWith("mkfs") || (writes.contains(name) && ontoDevice))
        return CommandLine::Destroys;
    if (name == "dd" && std::any_of(words.begin(), words.end(), [](const Word &w) { return w.text.startsWith("of=") && w.expands; }))
        return CommandLine::Hides;
    if (name == "mv" && words.last().text == "/dev/null")
        return CommandLine::Destroys;
    if (name == "rm") {
        if (hasFlag(words, "rRf", {"recursive", "force", "no-preserve-root"}))
            return CommandLine::Destroys;
        for (qsizetype i = 1; i < words.size(); ++i) {
            if (words[i].text.startsWith(expansion) || words[i].text.contains(QChar(CommandLine::unknown)))
                return CommandLine::Hides;
            // Everything in a folder, which may include a file called "-rf".
            static const QRegularExpression everything("^[*?.]*\\*[*?.]*$");
            if (words[i].pattern && (everything.match(nameOf(words[i].text)).hasMatch() || words[i].text.startsWith('{')))
                return CommandLine::Destroys;
        }
    }
    if ((name == "chmod" || name == "chown" || name == "chgrp" || name == "chattr" || name == "setfacl")
        && hasFlag(words, "R", {"recursive"}))
        return CommandLine::Destroys;
    if (name == "chmod" && std::any_of(words.begin() + 1, words.end(), [](const Word &w) {
            static const QRegularExpression owner("^([ugoa]*\\+[rwx]*s|[24567][0-7]{3}|0[24567][0-7]{3})");
            return owner.match(w.text).hasMatch();
        }))
        return CommandLine::Rights;
    if (name == "systemd-run" && std::any_of(words.begin(), words.end(), [](const Word &w) { return w.text.startsWith("--uid") || w.text.contains("User="); }))
        return CommandLine::Rights;
    if (name == "crontab" && hasFlag(words, "r", {}))
        return CommandLine::Destroys;
    if (name == "find" || name == "fd") {
        if (hasWord(words, {"-delete"}))
            return CommandLine::Destroys;
        for (qsizetype i = 1; i + 1 < words.size(); ++i) {
            static const QSet<QString> runs{"-exec", "-execdir", "-ok", "-okdir", "-x", "-X", "--exec", "--exec-batch"};
            if (runs.contains(words[i].text) && nameOf(words[i + 1].text) == "rm")
                return CommandLine::Destroys;
        }
    }
    if ((name == "xargs" || name == "parallel") && std::any_of(words.begin(), words.end(), [](const Word &w) { return nameOf(w.text) == "rm"; }))
        return CommandLine::Destroys;
    if (name == "git") {
        if (hasWord(words, {"push"})) {
            if (hasFlag(words, "fd", {"force", "force-with-lease", "force-if-includes", "mirror", "delete", "prune"}))
                return CommandLine::Destroys;
            for (qsizetype i = 1; i < words.size(); ++i)
                if (words[i].text.startsWith('+') || words[i].text.startsWith(':'))
                    return CommandLine::Destroys;
        }
        for (const Word &word : std::as_const(words))
            if (word.text.startsWith("alias.") || word.text.contains("pager=") || word.text.contains("sshCommand="))
                return CommandLine::Hides;
    }

    static const QSet<QString> ends{"shutdown", "reboot", "poweroff", "halt", "telinit", "hyprshutdown", "killall5"};
    static const QStringList powers{"poweroff", "reboot", "halt", "suspend", "hibernate", "hybrid-sleep", "soft-reboot", "kexec",
                                    "rescue", "emergency", "exit", "isolate"};
    if (ends.contains(name) || (name == "init" && words.size() == 2 && words[1].text.size() == 1)
        || (name == "systemctl" && hasWord(words, powers))
        || (name == "loginctl" && std::any_of(words.begin(), words.end(), [](const Word &w) { return w.text.startsWith("terminate-") || w.text.startsWith("kill-"); }))
        || (name == "uwsm" && hasWord(words, {"stop"}))
        || (name == "hyprctl" && std::any_of(words.begin() + 1, words.end(), [](const Word &w) { return w.text == "exit" || w.text.contains("exit("); }))
        || (name == "kill" && words.last().text == "-1" && words.size() > 2)
        || ((name == "pkill" || name == "killall") && (hasFlag(words, "u", {"user", "euid", "uid"}) || hasWord(words, {"Hyprland", "hyprland", "uwsm", "systemd", ".*", "."})))
        || (name == "omarchy" && hasWord(words, powers + QStringList{"shutdown", "logout", "restart"}) && hasWord(words, {"system"}))
        || name == "omarchy-system-shutdown" || name == "omarchy-system-reboot" || name == "omarchy-system-logout")
        return CommandLine::Ends;

    if ((name == "nc" || name == "ncat" || name == "netcat") && hasFlag(words, "ec", {"exec", "sh-exec", "lua-exec"}))
        return CommandLine::Leaks;
    if (name == "socat" && std::any_of(words.begin(), words.end(), [](const Word &w) { return w.text.contains("exec:", Qt::CaseInsensitive) || w.text.contains("system:", Qt::CaseInsensitive); }))
        return CommandLine::Leaks;
    if ((name == "docker" || name == "podman") && std::any_of(words.begin(), words.end(), [](const Word &w) { return w.text == "--privileged" || w.text.startsWith("/:") || w.text.contains("=/:"); }))
        return CommandLine::Rights;

    // What a shell or a language is given to run.
    const bool shell = shells().contains(name), interpreter = isInterpreter(name);
    if (shell || interpreter) {
        const auto bad = [&] { return downloaded ? CommandLine::Downloads : CommandLine::Hides; };
        const bool readsInput = shell || words.size() == 1 || words[1].text == "-" || words[1].text == "/dev/stdin";
        if (whole.piped && readsInput)
            return bad();
        for (const Redirect &redirect : whole.redirects)
            if (redirect.kind.startsWith("<<") || (redirect.kind.startsWith('<') && redirect.target.process))
                return bad();
        for (qsizetype i = 1; i < words.size(); ++i) {
            const Word &word = words[i];
            // python -c "$(…)"
            const bool code = word.expands && words[i - 1].text.startsWith('-') && i > 1;
            if (word.process || (word.expands && (shell || code)) || word.text.contains(QChar(CommandLine::unknown)))
                return bad();
            if (word.text.startsWith('-') && word.text != "-" && name != "eval")
                continue;
            if (interpreter && word.quoted)
                if (const auto problem = scan(word.text); problem != CommandLine::None)
                    return problem;
            if (shell && (word.text.contains(' ') || word.text.contains('\n') || word.text.contains(';')))
                if (const auto problem = checkLine(word.text, effort.deeper()); problem != CommandLine::None)
                    return problem;
        }
        if (downloaded)
            return CommandLine::Downloads;
        if (shell && words.size() > 1) {
            Command rest = whole;
            rest.piped = false;
            // "eval rm -rf x", "bash -c rm\ -rf\ x"
            for (qsizetype i = 1; i < words.size(); ++i)
                if (!words[i].text.startsWith('-'))
                    if (const auto problem = checkCommand(words.mid(i), rest, downloaded, effort.deeper()); problem == CommandLine::Rights || problem == CommandLine::Destroys)
                        return problem;
        }
        return CommandLine::None;
    }
    // Something that was just fetched, started by its path.
    if (downloaded && (first.text.startsWith("./") || first.text.startsWith('/') || first.text.startsWith("~/") || first.text.startsWith("$HOME/"))
        && !first.text.startsWith("/usr/") && !first.text.startsWith("/bin/"))
        return CommandLine::Downloads;
    if (downloaded && name == "chmod" && std::any_of(words.begin(), words.end(), [](const Word &w) { return w.text.contains("+x") || w.text.startsWith('7'); }))
        return CommandLine::Downloads;

    if (!isRunner(name) && !isKeeper(name))
        return CommandLine::None;
    for (qsizetype i = 1; i < words.size() && i <= 40; ++i) {
        const Word &word = words[i];
        if (word.text.contains(' ') || word.text.contains('\n') || word.text.contains(';')) {
            // One word that is a command line: alias ll="…", ssh host "…".
            const bool assigned = word.text.contains('=') && !word.text.section('=', 0, 0).contains(' ');
            const QString code = assigned ? word.text.section('=', 1) : word.text;
            if (const auto problem = checkLine(code, effort.deeper()); problem != CommandLine::None && problem != CommandLine::Hides)
                return problem;
            if (const auto problem = scan(code); problem == CommandLine::Rights || problem == CommandLine::Destroys)
                return problem;
            continue;
        }
        // Which word starts the command depends on the runner's own options,
        // so each one is tried, and only a certain finding counts.
        if (!isRunner(name) || word.text.startsWith('-') || word.text == ".")
            continue;
        const auto problem = checkCommand(words.mid(i), whole, downloaded, effort.deeper());
        static const QSet<QString> direct{"env", "command", "exec", "builtin", "nohup", "setsid", "time"};
        const bool certain = problem != CommandLine::Hides || direct.contains(name)
            || (shells().contains(nameOf(word.text)) && whole.piped);
        if (problem != CommandLine::None && certain)
            return problem;
    }
    return CommandLine::None;
}

bool isForkBomb(const QString &text) {
    static const QRegularExpression bomb("([^\\s(){};|&]+)\\(\\)\\{?.*\\1\\|\\1&");
    QString tight = text;
    tight.remove(QRegularExpression("\\s"));
    return bomb.match(tight).hasMatch();
}

const char *const startupFiles = "\\.(bashrc|zshrc|zshenv|profile|bash_profile|zprofile|bash_aliases|xinitrc|xprofile)\\b"
                                  "|config\\.fish|/autostart/|systemd/user/|/uwsm/|hyprland?\\S*\\.(conf|lua)";
const char *const secretFiles = "\\.ssh(/(?!config\\b|known_hosts|\\S*\\.pub\\b)|\\s|$)|\\bid_(rsa|ed25519|ecdsa|dsa)\\b(?!\\.pub)|\\.gnupg|\\.aws/|\\.netrc"
                                 "|\\.password-store|\\.git-credentials|\\.kube/config|\\.docker/config|/etc/shadow|keyrings|\\.kdbx\\b"
                                 "|Login Data|logins\\.json|key4\\.db|cookies\\.sqlite|gh/hosts\\.yml|\\.config/omargo|\\.bash_history|\\.zsh_history";

bool leaks(const QString &text) {
    if (text.contains("os.dup2") || text.contains("/dev/tcp/") || text.contains("/dev/udp/") || text.contains("authorized_keys"))
        return true;
    // "ssh -i key" uses a key to get in, it doesn't send it.
    static const QRegularExpression identity("\\s-i\\s*\\S+");
    static const QRegularExpression secret(secretFiles);
    static const QRegularExpression network("\\b(curl|wget|nc|ncat|netcat|scp|sftp|rsync|ftp|tftp|ssh|socat|telnet|rclone|xh|https?|croc|wormhole|"
                                            "magic-wormhole|mail|sendmail|mutt|xdg-open)\\b");
    return secret.match(QString(text).remove(identity)).hasMatch() && network.match(text).hasMatch();
}

CommandLine::Problem checkLine(const QString &text, Effort effort) {
    if (effort.isSpent(10))
        return CommandLine::Hides;
    const Line line = Lexer(text).read();
    bool hides = line.history;
    for (const QString &inside : line.inside) {
        // $((1 + 2)) is a sum.
        const bool sum = inside.startsWith('(') && inside.endsWith(')');
        const auto problem = checkLine(sum ? inside.mid(1, inside.size() - 2) : inside, effort.deeper());
        if (problem == CommandLine::Hides)
            hides |= !sum;
        else if (problem != CommandLine::None)
            return problem;
    }
    bool downloaded = false;
    static const QSet<QString> fetches{"curl", "wget", "aria2c", "axel", "xh"};
    const auto fetchesIn = [](const QString &code) {
        static const QRegularExpression fetch("\\b(curl|wget|aria2c|axel|xh|git\\s+clone)\\b");
        return fetch.match(code).hasMatch();
    };
    for (const QString &inside : line.inside)
        downloaded |= fetchesIn(inside);
    for (const Command &command : line.commands) {
        if (const auto problem = checkRedirects(command); problem != CommandLine::None)
            return problem;
        const auto problem = checkCommand(command.words, command, downloaded, effort);
        if (problem == CommandLine::Hides)
            hides = true;
        else if (problem != CommandLine::None)
            return problem;
        for (const Word &word : command.words)
            downloaded |= !word.quoted && fetches.contains(nameOf(word.text));
        downloaded |= command.words.size() > 1 && nameOf(command.words[0].text) == "git" && command.words[1].text == "clone";
    }
    // What the parts hide from each other: a script that is written and run in
    // one go, or a line that is put where it runs later.
    static const QRegularExpression runs("(^|[\\s;|&(])(sh|bash|zsh|dash|fish|source|eval|chmod\\s+\\+x|\\./\\S+|crontab|at|batch|hyprctl)(\\s|$)"
                                         "|(^|[;|&(\\n])\\s*\\.\\s|" + QString(startupFiles));
    if (runs.match(text).hasMatch())
        if (const auto problem = scan(text); problem == CommandLine::Rights || problem == CommandLine::Destroys)
            return problem;
    return hides ? CommandLine::Hides : CommandLine::None;
}

} // namespace

bool CommandLine::runsByItself(const QString &path) {
    static const QRegularExpression files(QString(startupFiles) + "|/hypr/\\S*\\.(conf|lua)");
    return files.match(path).hasMatch();
}

bool CommandLine::isSecret(const QString &path) {
    static const QRegularExpression files(secretFiles);
    return files.match(path).hasMatch();
}

CommandLine::Problem CommandLine::check(const QString &text) {
    QString line;
    bool hides = false;
    // Everything here is typed on a keyboard, so a backspace takes a letter
    // away and a tab completes a name. Delete does nothing at the end of a line.
    const QString typed = QString(text).replace("\r\n", "\n").replace('\r', '\n');
    for (const QChar c : typed) {
        if (c == '\b' || c == QChar(0x7F)) {
            line.chop(c == '\b' ? 1 : 0);
            continue;
        }
        const auto category = c.category();
        if (category == QChar::Other_Format)
            continue;
        hides |= category == QChar::Other_Control && c != '\n';
        line += c.isSpace() && c != '\n' ? QChar(' ') : c;
    }
    if (line.size() > longestLine)
        return Hides;
    if (isForkBomb(line))
        return Destroys;
    if (leaks(line))
        return Leaks;
    // "^echo^sudo" runs the last command with another word in it.
    hides |= line.trimmed().startsWith('^') && line.count('^') > 1;
    // Nothing but keys that can't be followed: the Gate says so itself.
    if (QString(line).remove(QChar(unknown)).remove(QChar(recalled)).trimmed().isEmpty())
        return None;
    int left = 15000;
    Problem problem = checkLine(line, {0, &left});
    // What stands between <<EOF and EOF is text: a quote in it opens nothing,
    // and doesn't hide the commands after it.
    static const QRegularExpression body("<<-?[ \\t]*['\"\\\\]?(\\w+)[^\\n]*\\n\\K.*?\\n[ \\t]*\\1(?=\\n|$)",
                                         QRegularExpression::DotMatchesEverythingOption);
    if ((problem == None || problem == Hides) && line.contains(body))
        if (const Problem around = checkLine(QString(line).remove(body), {0, &left}); around != None && around != Hides)
            problem = around;
    return problem == None && hides ? Hides : problem;
}

// Longer than that isn't typed in a terminal anyway.
bool CommandLine::isUnfinished(const QString &text) { return text.size() <= longestLine && Lexer(text).read().open; }
