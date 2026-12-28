#include "programfile.h"

#include <QSet>

namespace {

QString suffixOf(const QString &name) {
    // A dot or a space at the end is dropped by some programs, a quote or a
    // comma belongs to the sentence around it. With a ~ it is an old copy, which
    // opens as a text.
    QString file = name.section('/', -1).trimmed().toLower();
    while (!file.isEmpty() && !file.back().isLetterOrNumber() && file.back() != '~')
        file.chop(1);
    return file.contains('.') ? file.section('.', -1) : QString();
}

} // namespace

bool isPackageFile(const QString &name) {
    static const QSet<QString> suffixes{"exe", "msi", "msp", "msix", "scr", "deb", "rpm", "apk", "flatpak", "flatpakref", "flatpakrepo",
                                        "snap", "appimage", "run", "jar", "jnlp", "dmg", "pkg", "vsix", "xpi", "crx"};
    const QString file = name.section('/', -1).toLower();
    return suffixes.contains(suffixOf(name)) || file.contains(".pkg.tar");
}

bool isProgramFile(const QString &name) {
    static const QSet<QString> suffixes{
        "desktop", "sh", "bash", "zsh", "fish", "csh", "ksh", "command", "bin", "out", "elf", "com", "bat", "cmd", "ps1", "psm1", "vbs",
        "vbe", "js", "jse", "mjs", "cjs", "wsf", "wsh", "hta", "cpl", "lnk", "reg", "py", "pyw", "pyc", "pyz", "rb", "pl", "php", "lua",
        "tcl", "awk", "so", "ko", "service", "timer", "socket", "kwinscript", "plasmoid", "workflow", "ahk", "applescript", "scpt"};
    return isPackageFile(name) || suffixes.contains(suffixOf(name));
}
