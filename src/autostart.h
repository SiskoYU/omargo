#pragma once

#include <QString>

// Starts Omargo when the user logs in, the way every desktop knows: a file in
// ~/.config/autostart, which is there only while the setting is on.
class Autostart {
public:
    explicit Autostart(const QString &directory = {});

    bool enabled() const;
    bool set(bool enabled, QString *error = nullptr) const;

private:
    QString m_file;
};
