#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include "baricon.h"

// Against an Omarchy of its own: a folder, and scripts that do to it what the
// real commands do. It never comes near the bar that is on the screen.
class BarIconTests : public QObject {
    Q_OBJECT

private slots:
    void init() {
        m_home = std::make_unique<QTemporaryDir>();
        QDir(m_home->path()).mkpath("plugin/i18n");
        QDir(m_home->path()).mkpath("omarchy");
        write("omarchy/shell.json", without());
        script("omarchy", "echo \"$*\" >> log\n"
                          "case \"$1 $2\" in\n"
                          "'bar put') [ -e omarchy/plugins/omargo.status ] && cp with omarchy/shell.json ;;\n"
                          "'plugin disable') cp without omarchy/shell.json ;;\n"
                          "esac\n");
        script("omarchy-shell", "echo \"$*\" >> log\n");
        write("with", with());
        write("without", without());
    }

    void comesAndGoes() {
        BarIcon icon(places());
        QVERIFY(icon.available());
        QVERIFY(!icon.shown());
        QSignalSpy changed(&icon, &BarIcon::changed);
        icon.set(true);
        QVERIFY(icon.busy());
        QTRY_VERIFY(!icon.busy());
        QVERIFY(icon.shown());
        QCOMPARE(icon.problem(), QString());
        QCOMPARE(QFileInfo(link()).symLinkTarget(), m_home->filePath("plugin"));
        // The shell has to have seen it before it can put it anywhere.
        QCOMPARE(log(), QStringList({"shell rescanPlugins", "bar put omargo.status"}));
        QVERIFY(BarIcon(places()).shown());

        icon.set(false);
        QTRY_VERIFY(!icon.busy());
        QVERIFY(!icon.shown());
        QVERIFY(!QFileInfo(link()).isSymLink());
        QVERIFY(QFileInfo::exists(m_home->filePath("plugin/i18n")));
        QCOMPARE(log(), QStringList{"plugin disable omargo.status"});
        QVERIFY(changed.size() >= 4);
    }

    // Omargo was installed in another place before.
    void movesAlong() {
        QDir(m_home->path()).mkpath("omarchy/plugins");
        QVERIFY(QFile::link("/nonexistent/old", link()));
        BarIcon icon(places());
        icon.set(true);
        QTRY_VERIFY(!icon.busy());
        QVERIFY(icon.shown());
        QCOMPARE(QFileInfo(link()).symLinkTarget(), m_home->filePath("plugin"));
    }

    // Somebody's own version of it is theirs.
    void leavesAnOwnVersionAlone() {
        QDir(m_home->path()).mkpath("omarchy/plugins/omargo.status/mine");
        BarIcon icon(places());
        icon.set(true);
        QTRY_VERIFY(!icon.busy());
        QVERIFY(icon.shown());
        icon.set(false);
        QTRY_VERIFY(!icon.busy());
        QVERIFY(QFileInfo(link() + "/mine").isDir());
    }

    void saysWhatWentWrong() {
        script("omarchy", "echo 'something first' >&2; echo 'the bar is upside down' >&2; exit 1\n");
        BarIcon icon(places());
        icon.set(true);
        QTRY_VERIFY(!icon.busy());
        QVERIFY(!icon.shown());
        QCOMPARE(icon.problem(), QString("the bar is upside down"));
        // It says it is fine, and nothing comes of it.
        script("omarchy", "exit 0\n");
        icon.set(true);
        QTRY_VERIFY(!icon.busy());
        QCOMPARE(icon.problem(), QString("Omarchy's bar didn't answer. Try again in a moment."));
        QFile::remove(m_home->filePath("omarchy-shell.sh"));
        icon.set(true);
        QTRY_VERIFY(!icon.busy());
        QVERIFY(!icon.problem().isEmpty());
    }

    void onlyWithOmarchy() {
        BarIcon::Places none = places();
        none.omarchy = "/nonexistent/omarchy";
        QVERIFY(!BarIcon(none).available());
        none = places();
        none.plugin.clear();
        QVERIFY(!BarIcon(none).available());
        none = places();
        none.config += "/nothing";
        QVERIFY(!BarIcon(none).available());
    }

    // The user took it off the bar with Omarchy's own settings.
    void followsTheBar() {
        BarIcon icon(places());
        icon.set(true);
        QTRY_VERIFY(!icon.busy());
        write("omarchy/shell.json", without());
        icon.refresh();
        QVERIFY(!icon.shown());
        write("omarchy/shell.json", "{ broken");
        icon.refresh();
        QVERIFY(!icon.shown());
    }

    // How things are is on one line, and what the three buttons do on the next.
    void saysWhatItsButtonsDo() {
        const auto read = [](const QString &name) {
            QFile file(SOURCE_DIRECTORY "/share/omarchy-plugin/omargo.status/" + name);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        const QString icon = QString::fromUtf8(read("BarWidget.qml"));
        const QJsonObject english = QJsonDocument::fromJson(read("i18n/en.json")).object();
        const QJsonObject dutch = QJsonDocument::fromJson(read("i18n/nl.json")).object();
        QCOMPARE(dutch.keys(), english.keys());
        QVERIFY(icon.contains("tooltipText: strings.t(root.about) + \"\\n\" + strings.t(root.buttons)"));
        // Each word that either can be has its text.
        const qsizetype from = icon.indexOf("readonly property string about:"), to = icon.indexOf("function take(");
        QVERIFY(from > 0 && to > from);
        static const QRegularExpression quoted("[?:] \"(\\w+)\"");
        // The widget also uses the mood and microphone obstacle as keys.
        QStringList used{"confirming", "problem", "taken", "gone", "debugging"};
        for (auto found = quoted.globalMatch(icon.mid(from, to - from)); found.hasNext();)
            used << found.next().captured(1);
        QVERIFY2(used.contains("off") && used.contains("hearing") && used.contains("buttons") && used.contains("buttonsAbsent"), qPrintable(used.join(' ')));
        QVERIFY(used.contains("missing") && used.contains("buttonsMissing"));
        for (const QString &word : std::as_const(used)) {
            const QString text = english.value(word).toString();
            QVERIFY2(!text.trimmed().isEmpty(), qPrintable(word));
            QVERIFY2(!dutch.value(word).toString().trimmed().isEmpty(), qPrintable(word));
            QCOMPARE(text.contains("click", Qt::CaseInsensitive), word.startsWith("buttons"));
        }
        for (const char *key : {"buttons", "buttonsHearing"}) {
            for (const char *what : {"Click to ", "right-click to ", "middle-click to "})
                QVERIFY(english.value(key).toString().contains(what));
            for (const char *what : {"Klik om ", "rechtsklik om ", "middenklik om "})
                QVERIFY(dutch.value(key).toString().contains(what));
        }
        for (const QJsonObject &texts : {english, dutch}) {
            QVERIFY(texts.value("buttonsMissing").toString().contains("GitHub"));
            QVERIFY(texts.value("missing") != texts.value("absent"));
        }
    }

private:
    static QByteArray with() { return R"({"bar":{"layout":{"left":[{"id":"omarchy.menu"}],"right":[{"id":"omarchy.tray"},{"id":"omargo.status"}]}}})"; }
    static QByteArray without() { return R"({"bar":{"layout":{"left":[{"id":"omarchy.menu"}],"right":[{"id":"omarchy.tray"}]}}})"; }
    BarIcon::Places places() const {
        return {m_home->filePath("plugin"), m_home->filePath("omarchy"), m_home->filePath("omarchy.sh"), m_home->filePath("omarchy-shell.sh")};
    }
    QString link() const { return m_home->filePath("omarchy/plugins/omargo.status"); }
    void write(const QString &name, const QByteArray &what) {
        QFile file(m_home->filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(what);
    }
    void script(const QString &name, const QByteArray &what) {
        write(name + ".sh", "#!/bin/sh\ncd '" + m_home->path().toUtf8() + "'\n" + what);
        QFile::setPermissions(m_home->filePath(name + ".sh"), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }
    QStringList log() {
        QFile file(m_home->filePath("log"));
        if (!file.open(QIODevice::ReadOnly))
            return {};
        const QStringList lines = QString::fromUtf8(file.readAll()).split('\n', Qt::SkipEmptyParts);
        file.remove();
        return lines;
    }

    std::unique_ptr<QTemporaryDir> m_home;
};

QTEST_GUILESS_MAIN(BarIconTests)
#include "baricon_tests.moc"
