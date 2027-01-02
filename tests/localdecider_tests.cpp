#include <QDir>
#include <QJsonArray>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include "apps.h"
#include "decider.h"
#include "fakegraphicscard.h"
#include "settings.h"

namespace {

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

QStringList idsOf(const QJsonObject &body) { return body["questions"].toObject().keys(); }

} // namespace

// The model that decides on this PC itself.
class LocalDeciderTests : public QObject {
    Q_OBJECT

    struct Place {
        QTemporaryDir directory;
        SmallOllama ollama;
        Settings settings{directory.filePath("settings.json")};
        std::unique_ptr<Apps> apps;
        std::unique_ptr<Decider> decider;
        LocalDecider::Ai ai;

        explicit Place(const QStringList &names = {"Krita", "Firefox", "Spotify"}) {
            QDir().mkpath(directory.filePath("apps"));
            for (const QString &name : names) {
                QFile file(directory.filePath("apps/" + name.toLower() + ".desktop"));
                if (file.open(QIODevice::WriteOnly))
                    file.write("[Desktop Entry]\nType=Application\nExec=true\nName=" + name.toUtf8() + "\n");
            }
            apps = std::make_unique<Apps>(QStringList{directory.filePath("apps")});
        }
        void begin(int within = 900) {
            decider = std::make_unique<Decider>(&settings, nullptr, Decider::Places{QUrl("http://127.0.0.1:1/"), QUrl("http://127.0.0.1:1/"), within, 600});
            settings.setDecides("local");
            decider->here()->setPlace(ollama.address(), ai);
        }
        QString state() const { return decider->hereState(); }
        Decider::Answer ask(const QString &said, const QList<Window> &windows = {}) {
            Decider::Answer got;
            bool answered = false;
            decider->ask(said, *apps, windows, [&](const Decider::Answer &answer) {
                got = answer;
                answered = true;
            });
            [&] { QTRY_VERIFY(answered); }();
            return got;
        }
    };

private slots:
    // Nobody is asked anything for it until they want it.
    void isOffUntilItIsChosen() {
        Place place;
        place.decider = std::make_unique<Decider>(&place.settings, nullptr);
        place.decider->here()->setPlace(place.ollama.address(), {});
        place.decider->warmUp();
        QTest::qWait(50);
        QVERIFY(place.ollama.asked.isEmpty() && !place.decider->hasKey());
        QCOMPARE(place.state(), QString("unknown"));
    }

    void isFetchedWhenTheyWantThat() {
        Place place;
        place.begin();
        QTRY_COMPARE(place.state(), QString("missing"));
        QVERIFY2(place.decider->hereSays().contains("5.8 GB") && !place.decider->hereSays().contains("as well"), qPrintable(place.decider->hereSays()));
        QVERIFY(!place.decider->isFor("open the browser") && place.ollama.times("/api/pull") == 0);

        // Stopped halfway it is as it was.
        place.decider->fetchHere();
        QCOMPARE(place.state(), QString("fetching"));
        QTRY_VERIFY(place.ollama.pulling);
        place.decider->stopFetchingHere();
        QCOMPARE(place.state(), QString("missing"));
        QTRY_VERIFY(!place.ollama.pulling);

        place.decider->fetchHere();
        QTRY_VERIFY(place.ollama.pulling);
        place.ollama.progress({{"status", "pulling manifest"}});
        place.ollama.progress({{"digest", "one"}, {"total", 900}, {"completed", 300}});
        place.ollama.progress({{"digest", "two"}, {"total", 100}, {"completed", 100}});
        QTRY_VERIFY2(place.decider->hereSays().contains("40%"), qPrintable(place.decider->hereSays()));
        // What it gets is tried out at once.
        place.ollama.pulled();
        QTRY_COMPARE(place.state(), QString("works"));
        QVERIFY2(place.decider->hereSays().contains("It answered in 0."), qPrintable(place.decider->hereSays()));
        QVERIFY(place.decider->hasKey() && place.decider->isFor("open the browser"));
    }

    void saysWhatWentWrongWithTheDownload() {
        Place place;
        place.begin();
        QTRY_COMPARE(place.state(), QString("missing"));
        place.decider->fetchHere();
        QTRY_VERIFY(place.ollama.pulling);
        place.ollama.progress({{"error", "no space left on device"}});
        place.ollama.pulling->disconnectFromHost();
        QTRY_COMPARE(place.state(), QString("failed"));
        QVERIFY2(place.decider->hereSays().contains("no space left on device"), qPrintable(place.decider->hereSays()));
        // And it can be tried again.
        place.decider->test();
        QTRY_COMPARE(place.state(), QString("missing"));
    }

    // Both have to fit, with the AI there first, and then it has to be quick.
    void isTriedOut_data() {
        QTest::addColumn<double>("room");
        QTest::addColumn<double>("ai");
        QTest::addColumn<bool>("elsewhere");
        QTest::addColumn<int>("after");
        QTest::addColumn<QString>("state");
        QTest::newRow("alone") << 12.0 << 0.0 << false << 5 << "works";
        QTest::newRow("alone, and slow") << 6.0 << 0.0 << false << 150 << "slow";
        QTest::newRow("beside the AI") << 24.0 << 8.0 << false << 5 << "works";
        QTest::newRow("beside the AI, and slow") << 24.0 << 8.0 << false << 150 << "slow";
        QTest::newRow("no room for both") << 12.0 << 8.0 << false << 5 << "no_room";
        // An AI that finds no room beside it has it put away, and then it comes after the AI.
        QTest::newRow("only after the AI") << 23.5 << 13.5 << false << 5 << "works";
        QTest::newRow("only before the AI") << 15.2 << 6.2 << false << 5 << "no_room";
        QTest::newRow("the AI is in another program") << 24.0 << 8.0 << true << 5 << "works";
        QTest::newRow("no room beside another program") << 12.0 << 8.0 << true << 5 << "no_room";
    }
    void isTriedOut() {
        QFETCH(double, room);
        QFETCH(double, ai);
        QFETCH(bool, elsewhere);
        QFETCH(int, after);
        QFETCH(QString, state);
        Place place;
        place.ollama.has = true;
        place.ollama.room = room;
        place.ollama.after = after;
        place.ollama.models["ai:9b"] = ai;
        if (ai > 0)
            place.ai = {"ai:9b", elsewhere ? 0 : 32768, elsewhere, elsewhere ? place.ollama.address() + "/v1" : QString()};
        place.begin(400);
        QTRY_COMPARE(place.state(), state);
        QCOMPARE(place.decider->hasKey(), state == "works");
        // Where it is of no use it takes no room either.
        QTRY_COMPARE(place.ollama.isLoaded(LocalDecider::model), state == "works");
        QVERIFY(!place.decider->hereSays().isEmpty());

        // That is known from then on, also after a restart, until one of them is another one.
        const int asked = place.ollama.times("/v1/systemone");
        place.decider.reset();
        place.begin(400);
        QTRY_COMPARE(place.state(), state);
        QTest::qWait(50);
        QCOMPARE(place.ollama.times("/v1/systemone"), asked);
        place.decider.reset();
        place.ollama.digest = "second";
        place.begin(400);
        QTRY_VERIFY(place.ollama.times("/v1/systemone") > asked);
        QTRY_COMPARE(place.state(), state);
    }

    // What doesn't know what it is asked takes no room, and isn't tried at each start.
    void isLeftAloneWhenItDoesNotUnderstand() {
        Place place;
        place.ollama.has = true;
        place.ollama.picks = [](const QString &, const QJsonObject &, const QString &) { return QPair<QString, double>("none", 0.9); };
        place.begin();
        QTRY_COMPARE(place.state(), QString("failed"));
        QVERIFY2(place.decider->hereSays().contains("didn't understand"), qPrintable(place.decider->hereSays()));
        QTRY_VERIFY(!place.ollama.isLoaded(LocalDecider::model));
        const int asked = place.ollama.times("/v1/systemone");
        place.decider.reset();
        place.begin();
        QTRY_COMPARE(place.state(), QString("failed"));
        QVERIFY(place.decider->hereSays().contains("didn't understand"));
        QCOMPARE(place.ollama.times("/v1/systemone"), asked);
    }

    // One that takes forever is slow, and isn't given another forever.
    void isSlowWhenItNeverAnswers() {
        Place place;
        place.ollama.has = true;
        LocalDecider here(&place.settings, 400);
        int tries = 0;
        here.setTrial([&tries](const auto &done) {
            ++tries;
            done(false, 60000, {});
        });
        here.setOn(true);
        here.setPlace(place.ollama.address(), {});
        QTRY_COMPARE(here.state(), LocalDecider::Slow);
        QCOMPARE(tries, 1);
        QTRY_VERIFY(!place.ollama.isLoaded(LocalDecider::model));
        // And what goes wrong leaves it in memory no more than that.
        here.setTrial([](const auto &done) { done(false, 0, "It didn't answer."); });
        here.look(true);
        QTRY_COMPARE(here.state(), LocalDecider::Failed);
        QTRY_VERIFY(!place.ollama.isLoaded(LocalDecider::model));
    }

    // Another AI while the one before is tried: nothing of that is kept for this one.
    void startsAnewWithAnotherAi() {
        Place place;
        place.ollama.has = true;
        place.ollama.room = 24;
        place.ollama.models = {{"ai:9b", 8}, {"ai:30b", 20}};
        LocalDecider here(&place.settings, 400);
        std::function<void(bool, int, const QString &)> tried;
        here.setTrial([&tried](const auto &done) { tried = done; });
        here.setOn(true);
        here.setPlace(place.ollama.address(), {"ai:9b", 32768});
        QTRY_VERIFY(tried);
        here.setPlace(place.ollama.address(), {"ai:30b", 32768});
        std::exchange(tried, {})(true, 100, {});
        QCOMPARE(here.state(), LocalDecider::Trying);
        QTRY_COMPARE(here.state(), LocalDecider::NoRoom);
        // And when it goes wrong for the first, the second still gets its own.
        here.setPlace(place.ollama.address(), {});
        QTRY_VERIFY(tried);
        tried(true, 100, {});
        QCOMPARE(here.state(), LocalDecider::Works);
    }

    // Another program with the AI that isn't there, or wants a key: then nothing is known.
    void doesNotKnowWithoutTheOtherProgram() {
        Place place;
        place.ollama.has = true;
        place.ollama.room = 12;
        place.ollama.isOpen = false;
        place.ai = {"ai:9b", 0, true, place.ollama.address() + "/v1"};
        place.begin();
        QTRY_COMPARE(place.state(), QString("failed"));
        QVERIFY2(place.decider->hereSays().contains("gave no answer"), qPrintable(place.decider->hereSays()));
        QVERIFY(!place.ollama.isLoaded(LocalDecider::model));
        place.decider->here()->setKey([](const auto &done) { done("secret"); });
        place.decider->test();
        QTRY_COMPARE(place.state(), QString("no_room"));
    }

    // Back to an AI of which it is known that there is no room, halfway a trial with another one.
    void leavesNothingBehind() {
        Place place;
        place.ollama.has = true;
        place.ollama.room = 12;
        place.ollama.models = {{"ai:9b", 8}, {"ai:1b", 1}};
        LocalDecider here(&place.settings, 400);
        bool tried = false;
        here.setTrial([&tried](const auto &) { tried = true; });
        here.setOn(true);
        here.setPlace(place.ollama.address(), {"ai:9b", 32768});
        QTRY_COMPARE(here.state(), LocalDecider::NoRoom);
        here.setPlace(place.ollama.address(), {"ai:1b", 32768});
        QTRY_VERIFY(tried && place.ollama.isLoaded(LocalDecider::model));
        here.setPlace(place.ollama.address(), {"ai:9b", 32768});
        QTRY_COMPARE(here.state(), LocalDecider::NoRoom);
        QTRY_VERIFY(!place.ollama.isLoaded(LocalDecider::model));
    }

    // At login Ollama can be later than Omargo, or they only start it when they need it.
    void findsOllamaWhenItComesLater() {
        Place place;
        place.ollama.has = true;
        place.begin();
        QTRY_COMPARE(place.state(), QString("works"));
        place.decider.reset();
        const quint16 port = place.ollama.serverPort();
        const QString address = place.ollama.address();
        place.ollama.close();
        place.decider = std::make_unique<Decider>(&place.settings, nullptr);
        place.decider->here()->setPause(50, 100);
        place.decider->here()->setPlace(address, {});
        QTRY_COMPARE(place.state(), QString("no_ollama"));
        place.ollama.loaded.clear();
        QVERIFY(place.ollama.listen(QHostAddress::LocalHost, port));
        QTest::qWait(150);
        QCOMPARE(place.state(), QString("no_ollama"));
        // They begin to talk.
        place.decider->warmUp();
        QTRY_COMPARE(place.state(), QString("works"));
        QTRY_VERIFY(place.ollama.isLoaded(LocalDecider::model));

        // But what has to be tried first isn't tried while they talk.
        place.decider.reset();
        place.ollama.close();
        place.ollama.digest = "second";
        place.decider = std::make_unique<Decider>(&place.settings, nullptr);
        place.decider->here()->setPause(50, 100);
        place.decider->here()->setPlace(address, {});
        QTRY_COMPARE(place.state(), QString("no_ollama"));
        QVERIFY(place.ollama.listen(QHostAddress::LocalHost, port));
        QTest::qWait(150);
        const int asked = place.ollama.times("/v1/systemone");
        place.decider->warmUp();
        QTRY_COMPARE(place.state(), QString("unknown"));
        QTest::qWait(100);
        QCOMPARE(place.ollama.times("/v1/systemone"), asked);
    }

    void waitsUntilNothingElseGoesOn() {
        Place place;
        place.ollama.has = true;
        place.decider = std::make_unique<Decider>(&place.settings, nullptr);
        bool busy = true;
        place.decider->here()->setBusy([&busy] { return busy; });
        place.settings.setDecides("local");
        place.decider->here()->setPlace(place.ollama.address(), {});
        QTRY_COMPARE(place.ollama.times("/api/tags"), 1);
        QTest::qWait(50);
        QCOMPARE(place.ollama.times("/v1/systemone"), 0);
        // Unless they ask for it themselves.
        place.decider->test();
        QTRY_COMPARE(place.state(), QString("works"));
    }

    void saysWhatIsMissing() {
        Place place;
        place.ollama.has = place.ollama.tooOld = true;
        place.begin();
        QTRY_COMPARE(place.state(), QString("failed"));
        QVERIFY2(place.decider->hereSays().contains("too old"), qPrintable(place.decider->hereSays()));
        place.ollama.close();
        place.decider->here()->setPlace("http://127.0.0.1:1", {});
        QTRY_COMPARE(place.state(), QString("no_ollama"));
        QVERIFY(place.decider->hereSays().contains("Ollama"));
        // What doesn't fit is said before they get it.
        Place other;
        other.ai = {"ai:9b", 32768};
        other.begin();
        QTRY_COMPARE(other.state(), QString("missing"));
        QVERIFY(other.decider->hereSays().contains("16 GB") && !other.decider->hereSays().contains("Yours"));
        other.decider->here()->setPlace(other.ollama.address(), other.ai, 8);
        QVERIFY2(other.decider->hereSays().contains("Yours has 8.0 GB"), qPrintable(other.decider->hereSays()));
    }

    // Each question is as much work again, so it is asked no more than it takes.
    void asksOnlyWhatItNeeds() {
        Place place;
        place.ollama.has = true;
        place.begin();
        QTRY_COMPARE(place.state(), QString("works"));
        const QList<Window> windows{window("0x1", "Firefox", "2", true), window("0x2", "Spotify", "4")};
        QString kind = "open_app";
        double kindly = 0.97, which = 0.95;
        place.ollama.picks = [&](const QString &id, const QJsonObject &question, const QString &) {
            const QJsonObject criteria = question["criteria"].toObject();
            return QPair<QString, double>(id == "kind" ? kind : id == "order" ? "order" : id == "app" ? "Krita" : id == "window" ? "w2" : "7", id == "kind" ? kindly : id == "order" ? 0.95 : which);
        };
        const auto asked = [&](const QString &said) {
            place.ollama.questions.clear();
            const Decider::Answer answer = place.ask(said, windows);
            return answer.command.isValid() ? answer.command.say : "no: " + answer.why;
        };
        QCOMPARE(asked("I need something to draw with"), QString("Opening Krita"));
        QCOMPARE(place.ollama.questions.size(), 3);
        QCOMPARE(idsOf(place.ollama.questions[0]), (QStringList{"kind", "order"}));
        QCOMPARE(idsOf(place.ollama.questions[1]), QStringList{"app"});
        const auto whole = [&] { return place.ollama.questions.value(2)["questions"].toObject()["whole"].toObject()["instructions"].toString(); };
        QVERIFY2(whole().contains("only this: open the app Krita. Is that"), qPrintable(whole()));
        QVERIFY(!place.ollama.questions[0]["state"].toString().contains("Private title"));
        QCOMPARE(place.ollama.questions[0]["model"].toString(), LocalDecider::model);

        kind = "move_window";
        QCOMPARE(asked("The music belongs on number seven"), QString("Spotify to workspace 7"));
        QCOMPARE(idsOf(place.ollama.questions.value(1)), (QStringList{"window", "workspace"}));
        QVERIFY2(whole().contains("only this: move the window of Spotify to workspace 7. Is that"), qPrintable(whole()));
        // What is only a part of it is for the AI.
        place.ollama.whole = 0.6;
        QCOMPARE(asked("Music to seven, and a bit louder").section(", and", 0, 0), QString("no: Spotify to workspace 7 (95%), which may not be all of it (60%)"));
        place.ollama.whole = 0.9;
        // Closing takes more.
        kind = "close_window";
        kindly = 0.85;
        QVERIFY(asked("The music isn't needed now").startsWith("no: Closing Spotify (85%), which isn't enough"));
        kindly = 0.95;
        QCOMPARE(asked("The music isn't needed any more"), QString("Closing Spotify"));
        // One that isn't sure of the first isn't asked the second.
        kindly = 0.65;
        QVERIFY(asked("Something with the music perhaps").startsWith("no: "));
        QCOMPARE(place.ollama.questions.size(), 1);
        kind = "something_else";
        kindly = 0.97;
        QVERIFY(asked("Write a letter to my landlord").startsWith("no: something else"));
        QCOMPARE(place.ollama.questions.size(), 1);
        // Nor the third when it isn't sure of the second.
        kind = "open_app";
        which = 0.6;
        QVERIFY(asked("Install the thing to draw with").startsWith("no: Opening Krita (60%), which isn't enough"));
        QCOMPARE(place.ollama.questions.size(), 2);
    }

    // It takes no more than 52 choices at a time.
    void longListsGoInParts() {
        QStringList names;
        for (int i = 0; i < 120; ++i)
            names << QString("App %1").arg(i);
        Place place(names);
        place.ollama.has = true;
        place.begin();
        QTRY_COMPARE(place.state(), QString("works"));
        double other = 0.02;
        place.ollama.picks = [&](const QString &id, const QJsonObject &question, const QString &) {
            const QJsonObject criteria = question["criteria"].toObject();
            if (id == "kind" || id == "order")
                return QPair<QString, double>(id == "kind" ? "open_app" : "order", 0.97);
            return criteria.contains("App 77") ? QPair<QString, double>("App 77", 0.96) : criteria.contains("App 12") ? QPair<QString, double>("App 12", other) : QPair<QString, double>("none", 0.98);
        };
        place.ollama.questions.clear();
        QCOMPARE(place.ask("Get me number seventy seven").command.say, QString("Opening App 77"));
        const QJsonObject asked = place.ollama.questions.value(1)["questions"].toObject();
        int all = 0;
        for (const QJsonValue &question : asked) {
            const QJsonObject criteria = question["criteria"].toObject();
            QVERIFY(criteria.size() <= LocalDecider::mostChoices && criteria.contains("none"));
            all += int(criteria.size()) - 1;
        }
        QCOMPARE(all, 120);
        // Two that stand out, each among its own: then it isn't clear which.
        other = 0.9;
        QVERIFY(!place.ask("Get me one of the numbers").command.isValid());
    }

    // The AI isn't put out of memory for a question, so without it loaded it isn't asked.
    void isLoadedBeforeItIsAsked() {
        Place place;
        place.ollama.has = true;
        place.ai = {"ai:9b", 32768};
        place.begin();
        QTRY_COMPARE(place.state(), QString("works"));
        place.ollama.loaded = {"ai:9b"};
        const int asked = place.ollama.times("/v1/systemone");
        const Decider::Answer answer = place.ask("I need something to draw with");
        QVERIFY(!answer.command.isValid());
        QCOMPARE(answer.why, QString("it isn't loaded"));
        // But it is from then on.
        QTRY_VERIFY(place.ollama.isLoaded(LocalDecider::model) && place.ollama.isLoaded("ai:9b"));
        QCOMPARE(place.ollama.times("/v1/systemone"), asked + 1);
        QVERIFY(!place.decider->isFor("open the browser")); // For a moment.
        QTRY_VERIFY(place.decider->isFor("open the browser"));

        // With neither of them there it lets the AI go first.
        place.ollama.loaded.clear();
        place.decider->here()->setPause(50);
        place.decider->warmUp();
        QTest::qWait(200);
        QVERIFY(place.ollama.loaded.isEmpty());
        place.ollama.loaded = {"ai:9b"};
        QTRY_VERIFY(place.ollama.isLoaded(LocalDecider::model));
        QTest::qWait(50);

        // It is loaded when somebody begins to talk.
        place.ollama.loaded = {"ai:9b"};
        place.decider->warmUp();
        QTRY_VERIFY(place.ollama.isLoaded(LocalDecider::model));
        QCOMPARE(place.state(), QString("works"));
    }

    // A game may take the room that there was, and then the AI goes first.
    void makesWayForTheAi() {
        Place place;
        place.ollama.has = true;
        place.ai = {"ai:9b", 32768};
        place.begin();
        QTRY_COMPARE(place.state(), QString("works"));
        place.ollama.loaded = {"ai:9b"};
        place.ollama.room = 12;
        place.decider->warmUp();
        QTRY_COMPARE(place.state(), QString("no_room"));
        QTRY_VERIFY(!place.ollama.isLoaded(LocalDecider::model));
        QVERIFY(!place.decider->hasKey());
        // That isn't for good.
        place.ollama.room = 24;
        place.decider.reset();
        place.begin();
        QTRY_COMPARE(place.state(), QString("works"));
    }

    void restsLongerEachTimeItIsLate() {
        Place place;
        place.ollama.has = true;
        place.begin(300);
        QTRY_COMPARE(place.state(), QString("works"));
        place.ollama.after = 400;
        QVERIFY(place.ask("I need something to draw with").why.startsWith("no answer after"));
        QVERIFY(!place.decider->isFor("open the browser"));
    }

    void sortsAndPicksWithoutTheScreen() {
        Place place;
        place.ollama.has = true;
        place.begin();
        QTRY_COMPARE(place.state(), QString("works"));
        // Pictures are for the one of Google only, and the switch for that isn't about this.
        place.settings.setGlances(true);
        QVERIFY(!place.decider->looks() && !place.decider->mayLook() && place.decider->picks());
        double chance = 0.7;
        place.ollama.picks = [&](const QString &id, const QJsonObject &, const QString &) { return QPair<QString, double>(id == "meant" ? "correct" : "c2", chance); };
        Decider::Meant meant = Decider::Meant::Unsure;
        const auto sort = [&] {
            bool answered = false;
            place.decider->sort("Fill in the table", "no, in column C", [&](Decider::Meant what, const QString &) {
                meant = what;
                answered = true;
            });
            QTRY_VERIFY(answered);
        };
        int which = -2;
        const auto pick = [&] {
            which = -2;
            place.decider->answers("throw my edits out", "Save changes?", {"Save", "Don't Save", "Cancel"}, [&](int one, const QString &) { which = one; });
            QTRY_VERIFY(which != -2);
        };
        sort();
        QCOMPARE(meant, Decider::Meant::Correct);
        pick();
        QCOMPARE(which, 1);
        chance = 0.55;
        sort();
        QCOMPARE(meant, Decider::Meant::Unsure);
        pick();
        QCOMPARE(which, -1);
    }

    void leavesNothingInMemoryWhenItIsTurnedOff() {
        Place place;
        place.ollama.has = true;
        place.begin();
        QTRY_COMPARE(place.state(), QString("works"));
        QVERIFY(place.ollama.isLoaded(LocalDecider::model));
        place.settings.setDecides("");
        QTRY_VERIFY(!place.ollama.isLoaded(LocalDecider::model));
        QVERIFY(!place.decider->hasKey() && !place.decider->isFor("open the browser"));
    }

    void tellsTheAssistantThatNothingLeaves() {
        // A key of one of the others is no help here, and neither is the other way round.
        Place place;
        place.settings.setProviderOption("gemini-decision", "key", "saved");
        place.begin();
        QVERIFY(!place.decider->hasKey());
        place.decider->setKey("something");
        QVERIFY(place.settings.providerOption("local-decision", "key").isEmpty());
    }
};

QTEST_GUILESS_MAIN(LocalDeciderTests)
#include "localdecider_tests.moc"
