#pragma once

#include <QString>

// Reads a command line the way a shell would, far enough to see what Omargo
// never types into a terminal. It is a net, not a sandbox: a shell has endless
// ways to write the same command, which is why the Gate also asks before every
// Enter, and why a command that hides its own name is refused as well.
class CommandLine {
public:
    enum Problem {
        None,
        Rights, // sudo and its family.
        Destroys, // rm -r, mkfs, dd onto a disk, a forced push…
        Downloads, // Runs something straight from the internet, or decoded on the spot.
        Leaks, // Hands private files, or control of the PC, to somebody else.
        Ends, // Turns the PC off or ends the session.
        Hides, // Doesn't say which command it runs.
    };

    static Problem check(const QString &text);

    // Stands in a line for a key whose effect can't be followed.
    static constexpr char16_t unknown = 0xFFFD;
    // Only ever right behind that: what is there came from the history onto an
    // empty line, so the cursor is at its end.
    static constexpr char16_t recalled = 0xFFFC;
    // A file that a shell or the desktop runs by itself, by its path or its name
    // in a title, and one that holds keys, passwords or a history.
    static bool runsByItself(const QString &path);
    static bool isSecret(const QString &path);
    // The line goes on after an Enter: an open quote, a backslash, a pipe.
    static bool isUnfinished(const QString &text);
};
