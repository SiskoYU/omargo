#pragma once

#include <QObject>
#include <QString>

class Hyprland;
class Settings;

// The key combination that calls Omargo from anywhere. It is registered with
// Hyprland while Omargo runs, over its socket, so the user's own configuration
// stays as it is and a press arrives without starting a program.
class Shortcut : public QObject {
    Q_OBJECT
    // Why the combination doesn't work, or an empty text.
    Q_PROPERTY(QString problem READ problem NOTIFY problemChanged)

public:
    Shortcut(Hyprland *hyprland, Settings *settings, QObject *parent = nullptr);
    ~Shortcut() override;

    QString problem() const { return m_problem; }
    // "SUPER + ALT + O"; false, with a problem, when it can't be that one.
    Q_INVOKABLE bool set(const QString &keys);
    // As Hyprland writes it, or empty when it isn't a combination.
    static QString normalized(const QString &keys);

signals:
    void problemChanged();
    void down();
    void up();

private:
    void apply();
    // Registers these instead of what there was, or says why they can't be.
    QString bind(const QString &keys);
    void setProblem(const QString &problem);
    // What the combination does already, by the description of its binding.
    QString taken(const QString &keys) const;

    Hyprland *m_hyprland;
    Settings *m_settings;
    QString m_problem;
};
