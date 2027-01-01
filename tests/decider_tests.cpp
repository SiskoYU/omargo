#include <QDir>
#include <QJsonArray>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include "apps.h"
#include "fakedecider.h"
#include "secrets.h"
#include "settings.h"

namespace {

// A keyring that is only here.
class Ring : public Secrets {
public:
    void get(const QString &name, std::function<void(const QString &)> done) override {
        ++asked;
        done(kept.value(name));
    }
    void set(const QString &name, const QString &value, std::function<void(bool, const QString &)> done) override {
        if (broken) {
            done(false, "The keyring is locked.");
            return;
        }
        kept[name] = value;
        done(true, {});
    }
    void remove(const QString &name, std::function<void()> done) override {
        kept.remove(name);
        if (done)
            done();
    }
    QHash<QString, QString> kept;
    int asked = 0;
    bool broken = false;
};

Window window(const QString &address, const QString &appName, const QString &workspace, bool onScreen = false) {
    Window one;
    one.address = one.stableId = address;
    one.pid = 7;
    one.appClass = appName.toLower();
    one.appName = appName;
    one.title = "Private title";
    one.workspace = workspace;
    one.onScreen = one.focused = onScreen;
    return one;
}

QString shown(const Instant::Command &command) {
    if (!command.isValid())
        return {};
    const Action &action = command.actions.first();
    return QString("%1 %2 %3").arg(int(action.type) == int(Action::Open) ? "open" : action.type == Action::Focus ? "focus" : action.type == Action::CloseWindow ? "close" : action.type == Action::MoveWindow ? "move" : "?",
                                   action.window, action.text).simplified();
}

} // namespace

class DeciderTests : public QObject {
    Q_OBJECT

    struct Place {
        QTemporaryDir directory;
        FakeDecider server;
        Ring ring;
        Settings settings{directory.path() + "/settings.json"};
        Decider decider{&settings, &ring, server.places()};
        Apps apps{QStringList{directory.path() + "/apps"}};
        QList<Window> windows{window("0x1", "Browser", "2", true), window("0x2", "Sheets", "3")};
        QList<Decider::Answer> heard;

        explicit Place(const QString &which = "gemini") {
            QDir().mkpath(directory.path() + "/apps");
            install("pinta", "Pinta", "Image Editor");
            install("browser", "Browser", "Web Browser");
            // Nobody can tell these apart.
            install("twin1", "Twin", {});
            install("twin2", "Twin", {});
            settings.setDecides(which);
            decider.setKey("made-up-key");
        }
        void install(const QString &id, const QString &name, const QString &kind) {
            QFile file(directory.path() + "/apps/" + id + ".desktop");
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(QString("[Desktop Entry]\nType=Application\nName=%1\nGenericName=%2\nExec=true\n").arg(name, kind).toUtf8());
        }
        void ask(const QString &said) {
            decider.ask(said, apps, windows, [this](const Decider::Answer &answer) { heard << answer; });
        }
        QString answered(const QString &said) {
            const qsizetype before = heard.size();
            ask(said);
            return QTest::qWaitFor([&] { return heard.size() > before; }, 3000) ? shown(heard.last().command) : QString("nothing came");
        }
    };

private slots:
    void asksBothOfThemInTheirOwnWay_data() {
        QTest::addColumn<QString>("which");
        QTest::addColumn<QByteArray>("path");
        QTest::addColumn<QByteArray>("key");
        QTest::addColumn<QString>("state");
        QTest::newRow("gemini") << "gemini" << QByteArray("POST /gemini ") << QByteArray("x-goog-api-key: made-up-key") << "input";
        QTest::newRow("jev") << "jev" << QByteArray("POST /jev ") << QByteArray("authorization: bearer made-up-key") << "state";
    }
    void asksBothOfThemInTheirOwnWay() {
        QFETCH(QString, which);
        QFETCH(QByteArray, path);
        QFETCH(QByteArray, key);
        QFETCH(QString, state);
        Place place(which);
        place.server.picks({{"kind", "open_app"}, {"app", "Pinta"}});
        QCOMPARE(place.answered("I need something to draw with"), QString("open pinta.desktop"));
        QCOMPARE(place.heard.last().command.say, QString("Opening Pinta"));
        QCOMPARE(place.server.bodies.size(), 1);
        QVERIFY2(place.server.heads[0].startsWith(path) && place.server.heads[0].toLower().contains(key), place.server.heads[0]);
        const QJsonObject body = place.server.bodies[0], questions = body["questions"].toObject();
        QVERIFY(body[state].toString().contains("I need something to draw with"));
        QCOMPARE(body["model"].toString(), which == "gemini" ? QString("gemini-decision-2") : QString("jev-preview"));
        QCOMPARE(questions.keys(), (QStringList{"app", "kind", "order", "window", "workspace"}));
        for (const QJsonValue &question : questions)
            QVERIFY(question["type"] == "choice" && !question["instructions"].toString().isEmpty() && question["criteria"].toObject().size() >= 2);
        const QJsonObject apps = questions["app"]["criteria"].toObject();
        QCOMPARE(apps.keys(), (QStringList{"Browser", "Pinta", "none"}));
        QCOMPARE(apps["Pinta"].toString(), QString("Image Editor"));
        // What is in their windows is nobody's business.
        const QByteArray all = QJsonDocument(body).toJson();
        QVERIFY(all.contains("Sheets, workspace 3") && !all.contains("Private title") && !all.contains("made-up-key"));
    }

    // How surely it is for Omargo, apart from what is asked.
    void knowsWhetherItIsForOmargo_data() {
        QTest::addColumn<double>("order");
        QTest::addColumn<QString>("is");
        QTest::newRow("surely") << 0.95 << "order likely";
        QTest::newRow("likely") << 0.75 << "likely";
        QTest::newRow("no telling") << 0.5 << "";
        QTest::newRow("talk") << 0.1 << "talk";
    }
    void knowsWhetherItIsForOmargo() {
        QFETCH(double, order);
        QFETCH(QString, is);
        Place place;
        place.server.picks({{"kind", "open_app"}, {"app", "Pinta"}});
        place.server.answers["order"] = QJsonObject{{"type", "choice"}, {"choice", order > 0.5 ? "order" : "talk"}, {"confidence", 0.5},
                                                    {"probabilities", QJsonObject{{"order", order}, {"talk", 1 - order}}}};
        QCOMPARE(place.answered("something to draw with"), QString("open pinta.desktop"));
        const Decider::Answer &answer = place.heard.last();
        QStringList all;
        if (answer.isOrder)
            all << "order";
        if (answer.isLikelyOrder)
            all << "likely";
        if (answer.isTalk)
            all << "talk";
        QCOMPARE(all.join(' '), is);
    }

    // "This" is the one with the focus, and nobody else's when that is kept from it.
    void onlyTheOneInFrontIsThis() {
        Place place;
        place.server.picks({});
        place.answered("put this on desktop three");
        QVERIFY(place.server.bodies.first().value("questions")["window"]["criteria"]["w1"].toString().contains("in front"));
        place.windows[0].focused = false;
        place.windows[1] = window("0x9", {}, "3");
        place.answered("put this on desktop four");
        const QByteArray all = QJsonDocument(place.server.bodies[1]).toJson();
        QVERIFY(!all.contains("in front") && all.contains("an app without a name, workspace 3") && !all.contains("Private title"));
    }

    void whatItPicksIsDone_data() {
        QTest::addColumn<QMap<QString, QString>>("picks");
        QTest::addColumn<double>("chance");
        QTest::addColumn<QString>("does");
        using Picks = QMap<QString, QString>;
        QTest::newRow("open") << Picks{{"kind", "open_app"}, {"app", "Browser"}} << 0.8 << "open browser.desktop";
        QTest::newRow("no such app") << Picks{{"kind", "open_app"}} << 0.98 << QString();
        QTest::newRow("one that isn't there") << Picks{{"kind", "open_app"}, {"app", "Excel"}} << 0.98 << QString();
        QTest::newRow("not sure") << Picks{{"kind", "open_app"}, {"app", "Browser"}} << 0.6 << QString();
        QTest::newRow("workspace") << Picks{{"kind", "go_to_workspace"}, {"workspace", "4"}} << 0.8 << "focus workspace:4";
        QTest::newRow("next") << Picks{{"kind", "go_to_workspace"}, {"workspace", "next"}} << 0.8 << "focus workspace:+1";
        QTest::newRow("previous") << Picks{{"kind", "go_to_workspace"}, {"workspace", "previous"}} << 0.8 << "focus workspace:-1";
        QTest::newRow("which workspace") << Picks{{"kind", "go_to_workspace"}} << 0.98 << QString();
        QTest::newRow("eleven") << Picks{{"kind", "go_to_workspace"}, {"workspace", "11"}} << 0.98 << QString();
        QTest::newRow("window") << Picks{{"kind", "go_to_window"}, {"window", "w2"}} << 0.8 << "focus 0x2";
        QTest::newRow("no such window") << Picks{{"kind", "go_to_window"}, {"window", "w3"}} << 0.98 << QString();
        QTest::newRow("which window") << Picks{{"kind", "close_window"}} << 0.98 << QString();
        QTest::newRow("close") << Picks{{"kind", "close_window"}, {"window", "w1"}} << 0.95 << "close 0x1";
        QTest::newRow("close, not sure enough") << Picks{{"kind", "close_window"}, {"window", "w1"}} << 0.85 << QString();
        QTest::newRow("move") << Picks{{"kind", "move_window"}, {"window", "w2"}, {"workspace", "5"}} << 0.8 << "move 0x2 5";
        QTest::newRow("move, and not where") << Picks{{"kind", "move_window"}, {"window", "w2"}} << 0.98 << QString();
        QTest::newRow("move on") << Picks{{"kind", "move_window"}, {"window", "w2"}, {"workspace", "next"}} << 0.98 << QString();
        QTest::newRow("something else") << Picks{{"kind", "something_else"}, {"app", "Browser"}, {"window", "w1"}} << 0.98 << QString();
        QTest::newRow("something new") << Picks{{"kind", "delete_everything"}, {"app", "Browser"}} << 0.98 << QString();
        QTest::newRow("nothing") << Picks() << 0.98 << QString();
    }
    void whatItPicksIsDone() {
        QFETCH(QString, does);
        using Picks = QMap<QString, QString>;
        QFETCH(Picks, picks);
        QFETCH(double, chance);
        Place place;
        place.server.picks(picks, chance);
        QCOMPARE(place.answered("do that thing for me"), does);
        QVERIFY(!place.heard.last().why.isEmpty());
    }

    // It is asked while they may still go on, and again when they don't.
    void asksTheSameOnce() {
        Place place;
        place.server.picks({{"kind", "open_app"}, {"app", "Pinta"}});
        place.ask("something to draw with");
        place.ask("something to draw with");
        QTRY_COMPARE(place.heard.size(), 2);
        place.ask("something to draw with");
        QCOMPARE(place.heard.size(), 3);
        QCOMPARE(place.server.bodies.size(), 1);
        QCOMPARE(shown(place.heard.last().command), QString("open pinta.desktop"));
        // Another window can be another answer.
        place.windows.removeFirst();
        place.answered("something to draw with");
        QCOMPARE(place.server.bodies.size(), 2);
        // Whoever waits for one that nobody needs any more is told, and hears nothing twice.
        place.heard.clear();
        place.ask("and one more thing");
        place.ask("and another thing");
        QCOMPARE(place.heard.size(), 1);
        QVERIFY(!place.heard[0].command.isValid());
        QTRY_COMPARE(place.heard.size(), 2);
        QTest::qWait(50);
        QCOMPARE(place.heard.size(), 2);
    }

    void nobodyWaitsForItLong() {
        Place place;
        place.server.after = -1;
        QElapsedTimer clock;
        clock.start();
        QCOMPARE(place.answered("something to draw with"), QString());
        QVERIFY2(clock.elapsed() < 2000, qPrintable(QString::number(clock.elapsed())));
        QVERIFY(place.decider.trouble().isEmpty());
        // And not once more for the next one.
        QVERIFY(!place.decider.isFor("something to draw with"));
    }

    void saysWhatIsWrongWithTheKey_data() {
        QTest::addColumn<int>("status");
        QTest::addColumn<QByteArray>("answer");
        QTest::addColumn<QString>("trouble");
        QTest::newRow("401") << 401 << QByteArray("{}") << "Google turned the key down. Copy it once more.";
        QTest::newRow("403") << 403 << QByteArray("{}") << "Google turned the key down. Copy it once more.";
        QTest::newRow("400 of Google") << 400 << QByteArray(R"({"error":{"details":[{"reason":"API_KEY_INVALID"}]}})") << "Google turned the key down. Copy it once more.";
        QTest::newRow("400") << 400 << QByteArray("{}") << QString();
        QTest::newRow("429") << 429 << QByteArray("{}") << "Google allows no more for now. Until then your AI does it, as before.";
        QTest::newRow("500") << 500 << QByteArray("no JSON") << QString();
    }
    void saysWhatIsWrongWithTheKey() {
        QFETCH(int, status);
        QFETCH(QByteArray, answer);
        QFETCH(QString, trouble);
        Place place;
        place.server.status = status;
        place.server.trouble = answer;
        QCOMPARE(place.answered("something to draw with"), QString());
        QCOMPARE(place.decider.trouble(), trouble);
        QVERIFY(!place.decider.isFor("something to draw with"));
        // Another key gets another chance.
        place.server.status = 200;
        place.server.picks({{"kind", "open_app"}, {"app", "Pinta"}});
        place.decider.setKey("another-key");
        QVERIFY(place.decider.trouble().isEmpty() && place.decider.isFor("something to draw with"));
        QCOMPARE(place.answered("something to draw with"), QString("open pinta.desktop"));
    }

    void canBeTried_data() {
        QTest::addColumn<int>("status");
        QTest::addColumn<int>("after");
        QTest::addColumn<QString>("workspace");
        QTest::addColumn<QString>("outcome");
        QTest::addColumn<QString>("trouble");
        QTest::newRow("works") << 200 << 10 << "3" << "It works. Google answered in 0." << QString();
        QTest::newRow("slow") << 200 << 600 << "3" << "It works, but the answer took 0.6" << QString();
        QTest::newRow("something else") << 200 << 10 << "4" << "Google answered, but didn't understand the test." << QString();
        QTest::newRow("a wrong key") << 401 << 10 << "3" << QString() << "Google turned the key down. Copy it once more.";
        QTest::newRow("broken") << 500 << 10 << "3" << "Google answered with error 500." << QString();
    }
    void canBeTried() {
        QFETCH(int, status);
        QFETCH(int, after);
        QFETCH(QString, workspace);
        QFETCH(QString, outcome);
        QFETCH(QString, trouble);
        Place place;
        place.server.status = status;
        place.server.after = after;
        place.server.picks({{"kind", "go_to_workspace"}, {"workspace", workspace}});
        place.decider.test();
        QVERIFY(place.decider.testing() && place.decider.outcome().isEmpty());
        // Not twice at once.
        place.decider.test();
        QTRY_VERIFY(!place.decider.testing());
        QVERIFY2(outcome.isEmpty() ? place.decider.outcome().isEmpty() : place.decider.outcome().startsWith(outcome), qPrintable(place.decider.outcome()));
        QCOMPARE(place.decider.trouble(), trouble);
        QCOMPARE(place.server.bodies.size(), 1);
        // With nothing of theirs in it.
        const QJsonObject asked = place.server.bodies[0].value("questions").toObject();
        QCOMPARE(asked.keys(), QStringList({"kind", "order", "workspace"}));
        QCOMPARE(place.server.refused, 0);
        // What came of it is about this key, with this company.
        place.settings.setDecides("jev");
        QVERIFY(place.decider.outcome().isEmpty() && !place.decider.testing());
    }

    // Google wants something to choose from in every question.
    void asksNothingWithoutAChoice() {
        Place place;
        place.windows.clear();
        place.server.picks({{"kind", "go_to_workspace"}, {"workspace", "6"}});
        QCOMPARE(place.answered("hop over to workspace six"), QString("focus workspace:6"));
        // And whatever it says about what wasn't asked goes to the AI.
        place.server.picks({{"kind", "close_window"}, {"window", "w1"}});
        QCOMPARE(place.answered("away with the browser"), QString());
        QCOMPARE(place.server.refused, 0);
        // Nor more of them than it takes.
        for (int i = 0; i < 400; ++i)
            place.install("app" + QString::number(i), "App " + QString::number(i), {});
        Apps many(QStringList{place.directory.path() + "/apps"});
        QTRY_VERIFY(many.all().size() > 300);
        const QJsonObject asked = Decider::questions(many, {});
        QVERIFY(asked["app"]["criteria"].toObject().size() > 200 && asked["app"]["criteria"].toObject().size() <= 255);
    }

    // A real request isn't held up by it, nor the other way around.
    void isTriedBesideWhatIsAsked() {
        Place place;
        place.server.picks({{"kind", "open_app"}, {"app", "Pinta"}});
        place.decider.setKey("another-key", true);
        QVERIFY(place.decider.testing());
        QCOMPARE(place.answered("something to draw with"), QString("open pinta.desktop"));
        QTRY_VERIFY(!place.decider.testing());
        QCOMPARE(place.server.bodies.size(), 2);
        // Taken away while it is on its way.
        place.decider.test();
        place.decider.removeKey();
        QVERIFY(!place.decider.testing());
        QTest::qWait(100);
        QVERIFY(place.decider.outcome().isEmpty() && place.decider.trouble().isEmpty());
    }

    void isOffUntilThereIsAKey() {
        Place place({});
        QVERIFY(!place.decider.hasKey() && !place.decider.isFor("something to draw with") && place.ring.kept.isEmpty());
        QCOMPARE(place.answered("something to draw with"), QString());
        place.settings.setDecides("jev");
        QVERIFY(!place.decider.hasKey());
        place.decider.setKey("two words");
        QVERIFY(!place.decider.hasKey() && !place.decider.trouble().isEmpty());
        place.ring.broken = true;
        place.decider.setKey("jev-key");
        QVERIFY(!place.decider.hasKey());
        QCOMPARE(place.decider.trouble(), QString("The keyring is locked."));
        place.ring.broken = false;
        QSignalSpy changes(&place.decider, &Decider::changed);
        place.decider.setKey(" jev-key\n");
        QVERIFY(place.decider.hasKey() && place.decider.trouble().isEmpty() && !changes.isEmpty());
        QCOMPARE(place.ring.kept, (QHash<QString, QString>{{"jev-decision", "jev-key"}}));
        // The key is in the keyring, and nowhere else.
        place.settings.save();
        QFile file(place.directory.path() + "/settings.json");
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(!file.readAll().contains("jev-key"));
        // Each has its own.
        place.settings.setDecides("gemini");
        QVERIFY(!place.decider.hasKey());
        place.settings.setDecides("jev");
        QVERIFY(place.decider.hasKey());
        place.server.picks({{"kind", "open_app"}, {"app", "Pinta"}});
        QCOMPARE(place.answered("something to draw with"), QString("open pinta.desktop"));
        QVERIFY(place.server.heads.last().toLower().contains("bearer jev-key"));
        place.decider.removeKey();
        QVERIFY(!place.decider.hasKey() && place.ring.kept.isEmpty());
    }

    // The next time Omargo starts, the keyring is asked once and not before it is needed.
    void readsItsKeyWhenItIsNeeded() {
        Place place;
        place.server.picks({{"kind", "open_app"}, {"app", "Pinta"}});
        place.ring.asked = 0;
        Decider later(&place.settings, &place.ring, place.server.places());
        QVERIFY(later.hasKey());
        QCOMPARE(place.ring.asked, 0);
        later.warmUp();
        later.warmUp();
        QString came;
        later.ask("something to draw with", place.apps, place.windows, [&came](const Decider::Answer &answer) { came = shown(answer.command); });
        QTRY_COMPARE(came, QString("open pinta.desktop"));
        QCOMPARE(place.ring.asked, 1);
    }

    void sortsWhatIsSaidDuringATask() {
        Place place;
        const auto sorted = [&] {
            std::optional<Decider::Meant> found;
            place.decider.sort("put the days in \"column\" A", "I meant column B", [&found](Decider::Meant meant, const QString &) { found = meant; });
            [&] { QTRY_VERIFY(found); }();
            return *found;
        };
        using Meant = Decider::Meant;
        // To stop for something else throws the work away, so that takes more.
        for (const auto &[what, chance, meant] : {std::tuple("correct", 0.75, Meant::Correct), {"correct", 0.6, Meant::Unsure}, {"add", 0.75, Meant::Add}, {"stop", 0.95, Meant::Stop}, {"stop", 0.85, Meant::Unsure},
                                                  {"how_far", 0.95, Meant::HowFar}, {"how_far", 0.85, Meant::Unsure}, {"talk", 0.95, Meant::Talk}, {"talk", 0.85, Meant::Unsure}, {"other", 0.99, Meant::Unsure}, {"", 0.0, Meant::Unsure}}) {
            place.server.means(what, chance);
            QCOMPARE(sorted(), meant);
        }
        const QJsonObject body = place.server.bodies.last();
        QVERIFY2(body["input"].toString().contains("[\"put the days in \\\"column\\\" A\"]") && body["input"].toString().contains("[\"I meant column B\"]"), qPrintable(body["input"].toString()));
        // Nobody waits for it long.
        place.server.after = -1;
        QElapsedTimer since;
        since.start();
        QCOMPARE(sorted(), Meant::Unsure);
        QVERIFY(since.elapsed() < 2000);
    }

    // The plan says what to click on, and it is called a little different.
    void picksTheControlThatIsMeant() {
        Place place;
        const QStringList controls{"button: New order", "link: All orders", "button: Delete"};
        const auto picked = [&](const QStringList &from) {
            std::optional<int> found;
            place.decider.pick("show me \"my\" orders", "Orders", from, [&found](int which, const QString &) { found = which; });
            [&] { QTRY_VERIFY(found); }();
            return *found;
        };
        const auto answers = [&](const QString &choice, double chance) {
            place.server.answers = {{"control", QJsonObject{{"type", "choice"}, {"choice", choice}, {"confidence", 0.5}, {"probabilities", QJsonObject{{choice, chance}}}}}};
        };
        answers("c2", 0.97);
        const qsizetype before = place.server.bodies.size();
        // It goes by what they chose for the screen.
        QCOMPARE(picked(controls), -1);
        QCOMPARE(place.server.bodies.size(), before);
        place.settings.setGlances(true);
        QCOMPARE(picked(controls), 1);
        QCOMPARE(place.server.bodies.size(), before + 1);
        const QJsonObject body = place.server.bodies.last();
        QCOMPARE(body["model"].toString(), QString("gemini-decision-2"));
        QVERIFY2(body["input"].toString().contains("The user said: [\"show me \\\"my\\\" orders\"]\nIts plan says that the next click is on: [\"Orders\"]"), qPrintable(body["input"].toString()));
        QVERIFY(QJsonDocument(body["questions"].toObject()).toJson().contains("link: All orders"));
        // Not sure enough, none of them, or one that isn't there.
        answers("c2", 0.8);
        QCOMPARE(picked(controls), -1);
        answers("none", 0.99);
        QCOMPARE(picked(controls), -1);
        answers("c9", 0.99);
        QCOMPARE(picked(controls), -1);
        place.server.answers = {};
        QCOMPARE(picked(controls), -1);
        place.server.status = 500;
        QCOMPARE(picked(controls), -1);
        // More than it takes.
        const qsizetype asked = place.server.bodies.size();
        QCOMPARE(picked(QStringList(251, "button: Next")), -1);
        QCOMPARE(picked({}), -1);
        QCOMPARE(place.server.bodies.size(), asked);
    }

    // What an app asks, and what they say to that in words of their own.
    void picksTheButtonThatIsMeant() {
        Place place;
        const QStringList buttons{"Don’t Save", "Cancel", "Save"};
        const auto picked = [&] {
            std::optional<int> found;
            place.decider.answers("I don't \"need\" it", "Save changes to Letter?", buttons, [&found](int which, const QString &) { found = which; });
            [&] { QTRY_VERIFY(found); }();
            return *found;
        };
        const auto answers = [&](const QString &choice, double chance) {
            place.server.answers = {{"control", QJsonObject{{"type", "choice"}, {"choice", choice}, {"confidence", 0.5}, {"probabilities", QJsonObject{{choice, chance}}}}}};
        };
        answers("c1", 0.97);
        QCOMPARE(picked(), -1);
        QVERIFY(place.server.bodies.isEmpty());
        place.settings.setGlances(true);
        QCOMPARE(picked(), 0);
        const QJsonObject body = place.server.bodies.last();
        QVERIFY2(body["input"].toString().contains("asks them something: [\"Save changes to Letter?\"]\nThe user said: [\"I don't \\\"need\\\" it\"]"), qPrintable(body["input"].toString()));
        QVERIFY(QJsonDocument(body["questions"].toObject()).toJson().contains("Don’t Save"));
        answers("c1", 0.8);
        QCOMPARE(picked(), -1);
        answers("none", 0.99);
        QCOMPARE(picked(), -1);
    }

    // There is nothing left to see of what was done in a window that has closed.
    void isSureSoonerOfWhatHasClosed() {
        const auto sees = [](double done, bool closed) {
            return Decider::saw({{"done", QJsonObject{{"noul", done}}}, {"tells", QJsonObject{{"noul", 0.0}}}, {"there", QJsonObject{{"noul", 1.0}}}}, {}, closed).done;
        };
        QVERIFY(sees(0.95, false) && !sees(0.85, false));
        QVERIFY(sees(0.85, true) && !sees(0.7, true));
    }

    // Only once the user turned that on as well, and only one of them can.
    void looksAtTheScreen() {
        Place place;
        const Decider::Look at{"open the\nmail \"now\"", "good morning", {"Click “Mail”", "Press Enter"}, "\xff\xd8 a picture", "image/jpeg", {}};
        const auto seen = [&] {
            std::optional<Decider::Seen> found;
            place.decider.look(at, 400, [&found](const Decider::Seen &seen) { found = seen; });
            [&] { QTRY_VERIFY(found); }();
            return *found;
        };
        place.server.sees(0.97, 0.98);
        const qsizetype before = place.server.bodies.size();
        QVERIFY(!place.settings.glances() && !place.decider.looks() && !seen().done);
        place.settings.setGlances(true);
        QVERIFY(place.decider.looks());
        QCOMPARE(place.server.bodies.size(), before);
        Decider::Seen found = seen();
        QVERIFY2(found.done && found.there && found.why.startsWith("done 97%, there 98%, after "), qPrintable(found.why));
        QCOMPARE(place.server.bodies.size(), before + 1);
        const QJsonObject body = place.server.bodies.last();
        QCOMPARE(body["model"].toString(), QString("gemini-decision-2"));
        QCOMPARE(body["questions"].toObject().keys(), QStringList({"done", "tells", "there"}));
        const QJsonArray input = body["input"].toArray();
        QCOMPARE(input.size(), 2);
        QCOMPARE(input[0]["text"].toString(), QString("An assistant works on the PC of a user.\nBefore this the user said: [\"good morning\"]\nThe user said: [\"open the mail \\\"now\\\"\"]\n"
                                                      "What it did for that, from first to last: Click “Mail”, Press Enter.\nThe screen now:"));
        QCOMPARE(QByteArray::fromBase64(input[1]["data"].toString().toLatin1()), at.picture);
        QCOMPARE(input[1]["mime_type"].toString(), QString("image/jpeg"));
        // Not sure enough, or there is something to tell them.
        place.server.sees(0.89, 0.94);
        found = seen();
        QVERIFY(!found.done && !found.there);
        place.server.sees(0.97, 0.98, 0.6);
        found = seen();
        QVERIFY(!found.done && found.there);
        // What it doesn't answer is no yes.
        place.server.answers.remove("tells");
        QVERIFY(!seen().done);
        place.server.answers = {{"done", QJsonObject{{"noul", "yes"}}}, {"there", 1}};
        found = seen();
        QVERIFY(!found.done && !found.there);
        // Jev can't.
        place.settings.setDecides("jev");
        place.decider.setKey("jev-key");
        QVERIFY(place.decider.hasKey() && !place.decider.looks());
        place.settings.setDecides("gemini");
        QVERIFY(place.decider.looks());
        place.settings.setGlances(false);
        QVERIFY(!place.decider.looks());
    }
    void tellsWhichPartIsntRight() {
        Place place;
        place.settings.setGlances(true);
        Decider::Look at{"put the days in column A and then a temperature for each in column B", "", {"Type text (57 letters)"}, "a picture", "image/jpeg", {}};
        at.parts = Decider::partsOf(at.said);
        const auto seen = [&] {
            std::optional<Decider::Seen> found;
            place.decider.look(at, 400, [&found](const Decider::Seen &seen) { found = seen; });
            [&] { QTRY_VERIFY(found); }();
            return *found;
        };
        place.server.sees(0.01);
        place.server.judges({"right", "wrong"});
        Decider::Seen found = seen();
        QCOMPARE(found.missing, QStringList());
        QCOMPARE(found.wrong, QStringList("a temperature for each in column B"));
        // The log says which one, and not what it is about.
        QVERIFY2(found.why.contains(", part 2 of 2 went wrong (97%)") && !found.why.contains("temperature"), qPrintable(found.why));
        const QJsonObject part = place.server.bodies.last()["questions"].toObject()["part2"].toObject();
        QCOMPARE(part["type"].toString(), QString("choice"));
        QVERIFY(part["instructions"].toString().contains("[\"a temperature for each in column B\"]"));
        QCOMPARE(part["criteria"].toObject().keys(), QStringList({"missing", "right", "unseen", "wrong"}));

        place.server.judges({"missing", "unseen"});
        found = seen();
        QVERIFY(found.wrong.isEmpty() && found.missing == QStringList("put the days in column A"));
        QVERIFY(found.why.contains(", part 1 of 2 isn't there (97%)"));
        // Not sure enough of it, or it takes all of it to be rather well.
        place.server.judges({"wrong", "missing"}, 0.7);
        found = seen();
        QVERIFY(found.wrong.isEmpty() && found.missing.isEmpty());
        place.server.sees(0.5);
        place.server.judges({"wrong", "missing"});
        found = seen();
        QVERIFY(found.wrong.isEmpty() && found.missing.isEmpty());
        // Anything else it says is no doubt.
        place.server.sees(0.01);
        place.server.answers["part1"] = QJsonObject{{"probabilities", QJsonObject{{"wrong", 40}, {"missing", "yes"}}}};
        place.server.answers["part2"] = "wrong";
        found = seen();
        QVERIFY(found.wrong.isEmpty() && found.missing.isEmpty());
        place.server.status = 500;
        found = seen();
        QVERIFY(found.wrong.isEmpty() && found.missing.isEmpty());
    }

    void takesARequestApart_data() {
        QTest::addColumn<QString>("said");
        QTest::addColumn<QStringList>("parts");
        QTest::newRow("one") << "open the mail from Robin" << QStringList("open the mail from Robin");
        QTest::newRow("sentences") << "Can you put the days in column A? And then put a temperature in column B, please." << QStringList({"Can you put the days in column A?", "put a temperature in column B, please"});
        QTest::newRow("in one sentence") << "write five flowers in row three, and the color of each next to it, and then count them" << QStringList({"write five flowers in row three", "the color of each next to it, count them"});
        QTest::newRow("Dutch") << "Zet de dagen in kolom A en dan in kolom B de temperatuur. Daarna een titel erboven." << QStringList({"Zet de dagen in kolom A", "in kolom B de temperatuur", "een titel erboven"});
        QTest::newRow("a list is one thing") << "mail Robin, Alex and Kim about the party" << QStringList("mail Robin, Alex and Kim about the party");
        QTest::newRow("too short to be one") << "Okay. Make it blue. Thanks!" << QStringList("Okay, Make it blue, Thanks!");
        QTest::newRow("a number") << "set the price to 3.50 and the weight to 1,5 kilo" << QStringList("set the price to 3.50 and the weight to 1,5 kilo");
        QTest::newRow("nothing else") << "Undo." << QStringList("Undo");
        QTest::newRow("nothing") << " ... " << QStringList();
        QTest::newRow("lines") << "make a red circle\nmake a blue square" << QStringList({"make a red circle", "make a blue square"});
    }
    void takesARequestApart() {
        QFETCH(QString, said);
        QFETCH(QStringList, parts);
        QCOMPARE(Decider::partsOf(said), parts);
        QVERIFY(Decider::partsOf(QString("write a word here. ").repeated(20)).size() == 6);
    }
    void looksNoFurtherWhenThatFails() {
        Place place;
        place.settings.setGlances(true);
        place.server.sees(1);
        place.server.after = -1;
        QString why;
        const Decider::Look at{"open the mail", {}, {"Click “Mail”"}, "a picture", "image/jpeg", {}};
        const auto look = [&](int within) { place.decider.look(at, within, [&why](const Decider::Seen &seen) { why = seen.done ? "done" : seen.why; }); };
        look(60);
        QTRY_VERIFY2(why.startsWith("no answer after"), qPrintable(why));
        // For a moment, and what is said isn't about that.
        QVERIFY(!place.decider.looks() && place.decider.isFor("something to draw with"));
        place.settings.setDecides("");
        place.settings.setDecides("gemini");
        QVERIFY(place.decider.looks());
        place.server.after = 5;
        place.server.status = 429;
        look(400);
        QTRY_COMPARE(why, QString("error 429"));
        QVERIFY(!place.decider.looks() && place.decider.trouble().contains("no more for now"));
    }

    void onlyForWhatCouldBeOnePlainThing() {
        Place place;
        QVERIFY(place.decider.isFor("something to draw with"));
        QVERIFY(!place.decider.isFor("draw"));
        QVERIFY(!place.decider.isFor("  "));
        QVERIFY(!place.decider.isFor(QString("write a letter ").repeated(10)));
    }
};

QTEST_GUILESS_MAIN(DeciderTests)
#include "decider_tests.moc"
