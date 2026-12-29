#include "foreground.h"

#include <QByteArrayList>
#include <QDir>
#include <QFile>

#include <algorithm>
#include <csignal>

namespace {

struct Process {
    qint64 pid = 0, parent = 0, group = 0, session = 0, front = 0;
    int terminal = 0;
    quint64 began = 0, work = 0;
    char state = 0;
    QByteArray name;

    bool isShellIn(qint64 window) const { return parent == window && session == pid && terminal != 0 && front > 0; }
    bool isCalledShell() const {
        static const QByteArrayList shells{"bash", "zsh", "fish", "sh", "dash", "ksh", "mksh", "nu", "elvish", "xonsh", "tcsh", "csh"};
        return shells.contains(name);
    }
};

Process process(qint64 pid) {
    Process found;
    QFile file(QStringLiteral("/proc/%1/stat").arg(pid));
    if (!file.open(QIODevice::ReadOnly))
        return found;
    const QByteArray line = file.readAll();
    // A name may have spaces and brackets in it.
    const qsizetype open = line.indexOf('('), close = line.lastIndexOf(')');
    const QByteArrayList fields = line.mid(close + 2).split(' ');
    if (open < 0 || close < open || fields.size() < 20)
        return found;
    found.name = line.mid(open + 1, close - open - 1);
    found.state = fields[0].isEmpty() ? 0 : fields[0][0];
    found.parent = fields[1].toLongLong();
    found.group = fields[2].toLongLong();
    found.session = fields[3].toLongLong();
    found.terminal = fields[4].toInt();
    found.front = fields[5].toLongLong();
    // The memory that what it ran has asked for, which no program does without.
    found.work = fields[8].toULongLong();
    found.began = fields[19].toULongLong();
    found.pid = pid;
    return found;
}

// A shell in which somebody types ignores the signals of its terminal, and one that
// works through a file doesn't.
bool hasPrompt(qint64 shell) {
    QFile file(QStringLiteral("/proc/%1/status").arg(shell));
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const QByteArray status = file.readAll();
    const qsizetype at = status.indexOf("\nSigIgn:");
    return at >= 0 && (status.mid(at + 8, status.indexOf('\n', at + 1) - at - 8).trimmed().toULongLong(nullptr, 16) >> (SIGTTOU - 1) & 1);
}

QList<Process> everything() {
    QList<Process> found;
    for (const QString &entry : QDir("/proc").entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Unsorted)) {
        bool isNumber = false;
        const qint64 pid = entry.toLongLong(&isNumber);
        if (isNumber)
            if (const Process one = process(pid); one.pid > 0)
                found << one;
    }
    return found;
}

} // namespace

Foreground::Shell Foreground::busy(qint64 terminal) {
    Shell found;
    if (terminal <= 0)
        return found;
    const QList<Process> all = everything();
    for (const Process &shell : all) {
        if (!shell.isShellIn(terminal) || shell.front == shell.group)
            continue;
        const Process front = process(shell.front);
        // A shell that was started in this one, and waits for a command itself.
        if (front.isCalledShell() && front.state == 'S' && hasPrompt(front.pid)
            && std::none_of(all.begin(), all.end(), [&front](const Process &other) { return other.group == front.group && other.pid != front.pid; }))
            continue;
        // These have shells of their own, here or elsewhere, and stay in front.
        static const QByteArrayList others{"tmux: client", "tmux", "screen", "zellij", "ssh", "mosh-client"};
        if (found.isValid() || others.contains(front.name))
            return {};
        const Process parent = process(front.parent);
        const Process &its = parent.isCalledShell() && parent.terminal == shell.terminal ? parent : shell;
        found = {its.pid, its.began, front.pid, front.began};
    }
    return found;
}

bool Foreground::isBack(Shell *shell, quint64 *work) {
    const Process now = process(shell->pid);
    if (work)
        *work = now.work;
    if (now.pid == 0 || now.began != shell->began)
        return true;
    const Process job = process(shell->job);
    const bool over = job.pid == 0 || job.began != shell->jobBegan || job.state == 'Z';
    if (now.front != now.group) {
        // Of a list of commands the next one. What the user runs while the first one
        // goes on in the background is something else.
        if (const Process front = process(now.front); over) {
            shell->job = front.pid;
            shell->jobBegan = front.began;
        }
        return false;
    }
    return over && now.state == 'S';
}

bool Foreground::atBashPrompt(qint64 terminal) {
    if (terminal <= 0)
        return false;
    const QList<Process> all = everything();
    int shells = 0;
    for (const Process &shell : all) {
        if (!shell.isShellIn(terminal))
            continue;
        ++shells;
        if (shell.name != "bash" || shell.front != shell.group)
            return false;
        // Something it runs for a key may read the keys as well.
        for (const Process &other : all)
            if (other.pid != shell.pid && other.group == shell.group)
                return false;
    }
    return shells > 0;
}
