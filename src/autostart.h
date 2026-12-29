#pragma once

#include <QString>

class Settings;

// Starts Omargo when the user logs in, the way every desktop knows: a file in
// ~/.config/autostart, which is there only while the setting is on.
class Autostart {
public:
    // Which program that is, is only told by a test.
    explicit Autostart(const QString &directory = {}, const QString &program = {});

    bool enabled() const;
    bool set(bool enabled, QString *error = nullptr) const;
    // Has the setting say how it is, and changes the file when the user changes the
    // setting. Whoever switches it off elsewhere meanwhile is right as well.
    void follow(Settings *settings) const;

private:
    bool write(QString *error = nullptr) const;
    // Puts the place of the program in a file of Omargo's own that has another one.
    void correct() const;

    QString m_file;
    QByteArray m_contents;
};
