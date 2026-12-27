#pragma once

#include <QString>

// Whether a file with this name is one that runs, or that installs something,
// when it is opened. Only the name is looked at: Apps::open() also looks at the
// file itself.
bool isProgramFile(const QString &name);
// The same, but only for what has no other use: a script is also a text.
bool isPackageFile(const QString &name);
