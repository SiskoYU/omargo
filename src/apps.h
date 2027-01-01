#pragma once

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>

// The apps the launcher shows, from their .desktop files.
struct App {
    QString id; // firefox.desktop
    QString name; // In the user's language.
    QString plainName; // Name without a language, when that differs.
    QString genericName;
    QStringList keywords;
    QString windowClass; // StartupWMClass, or the id without .desktop.
    bool terminal = false; // Runs in one, or is one.
    bool isValid() const { return !id.isEmpty(); }
};

class Apps : public QObject {
    Q_OBJECT

public:
    // Tests pass their own directories, first ones first.
    explicit Apps(const QStringList &directories = {}, QObject *parent = nullptr);

    // Re-reads only what changed since last time.
    const QList<App> &all();
    // The app a person means by this name ("chrome", "de rekenmachine",
    // "visual studio code"), or an invalid one when that isn't clear.
    App find(const QString &name);
    // What people call an app that is here while it has another name itself: "Excel" for any
    // spreadsheet, "Word" for any word processor. A speech model makes "OpenXcel" of that.
    QStringList calledOtherwise();

    // Starts an app the way Omarchy's launcher does.
    virtual bool launch(const App &app, QString *error = nullptr);
    // Opens a web address, file or folder with the app the user has for it.
    // Only http, https and mailto addresses, and existing files and folders.
    // Nothing that would run as a program: no .desktop files, scripts,
    // executables or packages.
    virtual bool open(const QString &target, QString *error = nullptr);
    // What the desktop has a program for: Omarchy its own, others the usual ones.
    enum Tool { LockScreen, TakeScreenshot };
    virtual bool use(Tool tool, QString *error = nullptr);
    static bool isAddress(const QString &target) { return !address(target).isEmpty(); }
    // Where a file or folder is, however it was written: with file: or ~ in
    // front, or from the home folder.
    static QString path(const QString &target);
    // Written as an address, a file or a folder, rather than as an app's name.
    static bool isPlace(const QString &target);
    // Files and folders of the user that go by this name, without it having to be
    // whole: only the ones that fit best, the newest first. Hidden ones stay out,
    // and it stops looking when that takes too long.
    static QStringList called(const QString &name, const QStringList &folders);
    // Documents, Downloads and the like.
    static QStringList ownFolders();
    virtual QStringList filesCalled(const QString &name) const { return called(name, ownFolders()); }
    // The full address for "example.com" or "somebody@example.com", or an empty
    // one for anything else. The Gate judges what this says, so that it never
    // looks at something other than what open() opens.
    static QUrl address(const QString &target);

private:
    // What an entry says besides what others need to know.
    struct Entry {
        App app;
        QString command; // Exec, as it stands in the file.
        QStringList categories;
        bool terminal = false;
    };
    void readAll();
    const Entry *entryOf(const QString &id) const;
    App only(const QList<const Entry *> &entries) const;
    App usedFor(const QString &mimeType) const;
    QByteArray stamp() const;

    QStringList m_directories;
    QStringList m_folders; // Those and the ones inside them.
    QList<App> m_apps;
    QList<Entry> m_entries;
    QByteArray m_stamp;
};
