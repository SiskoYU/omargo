#pragma once

#include <QtGlobal>

// What runs in a terminal, from what Linux says about its shell. Terminals
// don't tell what is on their screen. Only which process has the terminal is
// read, and what it is called: no command lines and no output.
namespace Foreground {

struct Shell {
    qint64 pid = 0;
    quint64 began = 0; // A number is given out again later.
    // What it ran when somebody last looked. With Ctrl+Z the shell is at its
    // prompt again while that isn't over.
    qint64 job = 0;
    quint64 jobBegan = 0;
    bool isValid() const { return pid > 0; }
};

// The shell in this terminal that has a command running, which may be one in
// another. Invalid when none has, or more than one, or when what runs has shells
// of its own.
Shell busy(qint64 terminal);
// Whether that shell is at its prompt again and its command over, or the shell
// gone. Work goes up with all it runs: in a loop it is at its prompt for a moment
// time and again, and only when nothing ran between two looks is that the end.
bool isBack(Shell *shell, quint64 *work = nullptr);
// Bash waits for a key in this terminal, and nothing else does.
bool atBashPrompt(qint64 terminal);

} // namespace Foreground
