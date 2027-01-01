#include <QtTest>

#include "compact.h"
#include "desk.h"
#include "ownsettings.h"
#include "tools.h"

namespace {

QVariantList models(const QStringList &names) {
    QVariantList all;
    for (const QString &name : names)
        all << QVariantMap{{"id", QString(name).toLower().replace(' ', '-')}, {"name", name}, {"fits", true}};
    return all;
}

QString called(const QString &said, const QVariantList &among) {
    QStringList found;
    for (const QVariant &one : OwnSettings::modelsCalled(said, among))
        found << one.toMap().value("name").toString();
    return found.join(", ");
}

} // namespace

class OwnSettingsTests : public QObject {
    Q_OBJECT

    static OwnSettings of(PlanDesk &desk) { return OwnSettings({&desk.settings, &desk.providers, &desk.speaker, &desk.voice, &desk.debugLog}); }

private slots:
    void knowsAModelByItsName_data() {
        QTest::addColumn<QString>("said");
        QTest::addColumn<QString>("is");
        const auto row = [](const char *said, const char *is) { QTest::newRow(said) << said << is; };
        row("Sol", "GPT-6.2 Sol");
        row("the Sol model", "GPT-6.2 Sol");
        row("GPT-6.2 Sol", "GPT-6.2 Sol");
        row("gpt 6.2 sol", "GPT-6.2 Sol");
        row("gpt-6.1-sol", "GPT-6.1 Sol");
        row("6.1 Sol", "GPT-6.1 Sol");
        row("Sol 6,1", "GPT-6.1 Sol");
        row("6 Sol", "GPT-6.2 Sol");
        row("het Terra-model", "GPT-6 Terra");
        row("Sol Mini", "GPT-6.3 Sol Mini");
        row("mini", "GPT-6.3 Sol Mini");
        // Not that number, all of them, something else as well, and none.
        row("5 Sol", "GPT-5.9 Sol");
        row("4 Sol", "");
        row("GPT", "");
        row("6.2", "");
        row("Terra in the title", "");
        row("Mars", "");
        row("", "");
    }
    void knowsAModelByItsName() {
        QFETCH(QString, said);
        QTEST(called(said, models({"GPT-6.1 Sol", "GPT-6.3 Sol Mini", "GPT-6.2 Sol", "GPT-5.9 Sol", "GPT-6 Terra", "GPT-6.2 Astra"})), "is");
    }
    void isNotSureWhichModel() {
        const QVariantList some = models({"Claude Opus 5.6", "Claude Sonnet 5", "Claude Sonnet 4.5"});
        QCOMPARE(called("sonnet", some), QString("Claude Sonnet 5"));
        QCOMPARE(called("claude", some), QString());
        // Large and small are two kinds, and neither is the newer one.
        QCOMPARE(called("qwen", models({"Qwen3.5 9b", "Qwen3.6 27b", "Gemma 4"})), QString("Qwen3.5 9b, Qwen3.6 27b"));
        QCOMPARE(called("qwen 3.6", models({"Qwen3.5 9b", "Qwen3.6 27b", "Gemma 4"})), QString("Qwen3.6 27b"));
        // Who made it is no name of a model.
        const QVariantList many = models({"OpenAI: GPT-6.2 Sol", "OpenAI: GPT-6.2 Astra", "Mistral: Large 4"});
        QCOMPARE(called("Mistral", many), QString());
        QCOMPARE(called("Mistral Large", many), QString("Mistral: Large 4"));
        QVariantList gone = models({"GPT-6.2 Sol", "GPT-6 Terra"});
        gone[1] = QVariantMap{{"id", "gpt-6-terra"}, {"name", "GPT-6 Terra"}, {"fits", false}};
        QCOMPARE(called("Terra", gone), QString());
    }

    void changesTheModel() {
        PlanDesk desk;
        const OwnSettings own = of(desk);
        const OwnSettings::Change change = own.change("model", "Terra");
        QVERIFY(change.isPossible() && !change.already && change.title.isEmpty());
        QCOMPARE(change.say, QString("GPT-6 Terra from now on"));
        QCOMPARE(desk.model(), QString("gpt-6.2-sol"));
        own.make(change);
        QCOMPARE(desk.model(), QString("gpt-6-terra"));
        QVERIFY(own.change("model", "terra").already);
        const QString why = own.change("model", "Mars").why;
        QVERIFY2(why.contains("Mars") && why.contains("GPT-6.2 Sol, GPT-6.1 Sol, GPT-6.2 Astra, GPT-6 Terra"), qPrintable(why));
    }

    void fastModeIsNotForEveryModel() {
        PlanDesk desk;
        const OwnSettings own = of(desk);
        own.make(own.change("fast_mode", "on"));
        QVERIFY(desk.providers.current().value("fast").toBool());
        QVERIFY(own.change("fast_mode", "true").already);
        own.make(own.change("fast_mode", "off"));
        QVERIFY(!desk.providers.current().value("fast").toBool());
        own.make(own.change("model", "Terra"));
        QCOMPARE(own.change("fast_mode", "on").why, QString("GPT-6 Terra has no fast mode."));
        QVERIFY(own.change("fast_mode", "off").isPossible());
        desk.providers.choose("ollama");
        QVERIFY(own.change("fast_mode", "on").why.contains("ChatGPT plan"));
    }

    void talkingBackNeedsAVoice() {
        PlanDesk desk;
        const OwnSettings own = of(desk);
        desk.settings.setSpeaks(false);
        QVERIFY(own.change("answer_aloud", "on").why.contains("no voice"));
        desk.speaks();
        own.make(own.change("answer_aloud", "on"));
        QVERIFY(desk.settings.speaks());
        own.make(own.change("answer_aloud", "off"));
        QVERIFY(!desk.settings.speaks());
        QVERIFY(!own.change("answer_aloud", "louder").isPossible());
    }

    void changesTheVoice() {
        PlanDesk desk;
        const OwnSettings own = of(desk);
        QVERIFY(own.change("voice", "Marin").why.contains("no other voice"));
        for (const char *name : {"codex", "player"})
            program(desk.directory, name, "exit 1\n");
        desk.speaks();
        const QVariantList voices = desk.speaker.voices();
        QVERIFY(voices.size() > 2);
        const QString second = voices[1].toMap().value("id").toString();
        own.make(own.change("voice", second.toUpper()));
        QCOMPARE(desk.settings.voice(), second);
        own.make(own.change("voice", "a voice on this PC"));
        QCOMPARE(desk.settings.voice(), QString("here"));
        QVERIFY(own.change("voice", "Pavarotti").why.contains(voices[0].toMap().value("name").toString()));
    }

    void whatSeesOrDoesMoreIsAskedForFirst() {
        PlanDesk desk;
        desk.hears("");
        const OwnSettings own = of(desk);
        const auto goes = [&](const char *setting, const char *value, bool asks) {
            const OwnSettings::Change change = own.change(setting, value);
            if (!change.isPossible() || change.title.isEmpty() == asks || (asks && change.detail.isEmpty()))
                return false;
            own.make(change);
            return own.change(setting, value).already;
        };
        QVERIFY(goes("sees", "window", false) && desk.settings.view() == "window");
        QVERIFY(goes("sees", "screen", true) && desk.settings.view() == "screen");
        QVERIFY(goes("asks_first", "every_step", false) && desk.settings.confirm() == "always");
        QVERIFY(goes("asks_first", "risky_steps", true) && desk.settings.confirm() == "risky");
        QVERIFY(goes("voice_goes_to", "this_pc", false) && desk.settings.hearing() == "here");
        QVERIFY(goes("voice_goes_to", "ai", true) && desk.settings.hearing() == "ai");
        QVERIFY(goes("listening", "held", false) && desk.settings.talking() == "held");
        // To stop listening for now changes nothing that is kept.
        desk.settings.setTalking("always");
        const OwnSettings::Change off = own.change("listening", "off");
        QVERIFY(off.isPossible() && !off.already && off.title.isEmpty() && off.value == "off");
        own.make(off);
        QCOMPARE(desk.settings.talking(), QString("always"));
        desk.settings.setTalking("held");
        QVERIFY(goes("listening", "always", true) && desk.settings.talking() == "always");
        QVERIFY(goes("pointer_speed", "calm", false) && desk.settings.speed() == "calm");
        QVERIFY(goes("language", "Dutch", false) && desk.settings.speechLanguage() == "nl");
        QVERIFY(goes("language", "Deutsch", false) && desk.settings.speechLanguage() == "de");
        QVERIFY(goes("language", "any", false) && desk.settings.speechLanguage().isEmpty());
        QVERIFY(goes("asks_to_close", "off", true) && !desk.settings.asksToClose());
        QVERIFY(goes("asks_to_close", "on", false) && desk.settings.asksToClose());
        desk.settings.setConfirm("always");
        QVERIFY(own.change("asks_to_close", "off").detail.contains("before every step"));
        desk.settings.setConfirm("risky");
        QVERIFY(goes("debug_log", "on", false) && desk.settings.debug());
        QVERIFY(goes("debug_log", "off", true) && !desk.settings.debug());
        QVERIFY(!own.change("language", "Klingon").isPossible());
        QVERIFY(own.change("pointer_speed", "warp").why.contains("calm, balanced, fast"));
    }

    void knowsWhatPeopleCallThem() {
        const auto called = [](const QStringList &names) {
            QVariantList models;
            for (const QString &name : names)
                models << QVariantMap{{"name", name}};
            return OwnSettings::kindsOf(models).join(", ");
        };
        QCOMPARE(called({"GPT-6.2 Sol", "GPT-6.1 Terra", "GPT-6.1 Sol", "GPT-6 Luna"}), QString("Sol, Terra, Luna"));
        QCOMPARE(called({"OpenAI: GPT-6.2 Sol", "qwen3.5:4b", "GPT-5"}), QString("Sol"));
    }

    // The microphone doesn't open by itself, and not every model understands sound.
    void saysNothingThatIsntSo() {
        PlanDesk desk;
        const OwnSettings own = of(desk);
        QVERIFY(own.change("listening", "always").say.contains("shortcut"));
        QVERIFY(own.change("voice_goes_to", "ai").isPossible());
        desk.providers.setModel("codex", "gpt-6-terra");
        QVERIFY(own.change("voice_goes_to", "ai").why.contains("GPT-6 Terra can't listen"));
        QVERIFY(own.change("voice_goes_to", "ai").already && !own.change("voice_goes_to", "ai").isPossible());
    }

    void anotherAiHasToBeReadyAndAgreedTo() {
        PlanDesk desk;
        const OwnSettings own = of(desk);
        QVERIFY(own.change("ai", "Codex").already || own.change("ai", "codex").already);
        QVERIFY(own.change("ai", "HAL").why.contains("There is no AI “HAL”"));
        QVERIFY(own.change("ai", "anthropic").why.contains("isn't ready"));
        // A model of the AI in use, called an AI.
        const OwnSettings::Change model = own.change("ai", "Astra");
        QCOMPARE(model.setting, QString("model"));
        QVERIFY(model.isPossible() && model.say.contains("Astra"));
        desk.providers.choose("ollama");
        const OwnSettings::Change back = own.change("ai", "codex");
        QVERIFY(back.isPossible() && !back.title.isEmpty() && back.detail.contains("OpenAI"));
        // Agreeing to where the screen goes is for the user, in Settings.
        desk.settings.setConsented("codex", false);
        QVERIFY(own.change("ai", "codex").why.contains("Settings"));
        QVERIFY(!own.described().contains("Can also be"));
        desk.settings.setConsented("codex", true);
        QVERIFY(own.described().contains("Can also be"));
        own.make(back);
        QCOMPARE(desk.settings.provider(), QString("codex"));
    }

    void whatIsForSettingsStaysThere() {
        PlanDesk desk;
        const OwnSettings own = of(desk);
        for (const char *setting : {"private_apps", "privateApps", "key", "shortcut", "instructions", "consented", "cookies", "server", ""})
            QVERIFY2(!own.change(setting, "on").isPossible(), setting);
        for (const QString &name : OwnSettings::names())
            QVERIFY2(own.described().contains("- " + name + ':') || name == "voice", qPrintable(name));
        QVERIFY(own.described().contains("GPT-6.2 Sol, which is what you are now"));
        QVERIFY(own.described().contains("GPT-6.2 Astra (The strongest.)"));
        // Which apps are private is nobody else's business.
        desk.settings.setPrivateApps({"org.diary.Diary"});
        QVERIFY(!own.described().contains("diary", Qt::CaseInsensitive));
    }

    void marksOnlyWhatIsLogged() {
        PlanDesk desk;
        const OwnSettings own = of(desk);
        QVERIFY(own.change("mark", "log that").why.contains("debug log is off"));
        desk.debugLog.set(true);
        own.make(own.change("mark", "log that"));
        QCOMPARE(desk.debugLog.marked(), 1);
        // Heard as a complaint it has one already.
        QVERIFY(own.change("mark", "That's not right. Log that.").already);
    }

    // — The command bar —

    void putsTheCommandBarOnAndOff() {
        PlanDesk desk;
        const OwnSettings own = of(desk);
        for (const auto &[said, kept] : {std::pair("on", "bar"), std::pair("off", "off"), std::pair("compact", "compact"), std::pair("bar", "bar")}) {
            const OwnSettings::Change change = own.presentation(said);
            QVERIFY(change.isPossible() && !change.already && !change.say.isEmpty() && change.title.isEmpty());
            own.make(change);
            QCOMPARE(desk.settings.presentation(), QString(kept));
            QVERIFY(own.presentation(said).already);
        }
        // An AI that asks for it hears what it always heard.
        QVERIFY(!OwnSettings::names().contains("presentation"));
        QCOMPARE(own.change("presentation", "off").why, own.change("wallpaper", "off").why.replace("wallpaper", "presentation"));
    }

    // Every word that goes to an AI is as it was before there was a command bar.
    // Whoever changes one of those on purpose puts the new sum here: the test says
    // what it is.
    void nothingOfTheCommandBarGoesToTheAi() {
        QCryptographicHash all(QCryptographicHash::Sha256);
        for (const Units units : {Units::Pixels, Units::Normalized})
            for (const bool roomy : {true, false}) {
                all.addData(QJsonDocument(Tools::definitions(units, roomy)).toJson());
                for (const bool points : {true, false})
                    all.addData(Tools::instructions("Mine.", "Close window", "refuse", units, points, roomy, "Firefox").toUtf8());
            }
        for (const bool yes : {true, false}) {
            all.addData(Tools::instructions({}, {}, {}, Units::Pixels, true, true, {}, yes).toUtf8());
            all.addData(Tools::lookOver(yes).toUtf8());
        }
        all.addData(Compact::instructions().toUtf8());
        all.addData(QJsonDocument(Compact::definitions()).toJson());
        PlanDesk desk;
        const OwnSettings own = of(desk);
        all.addData(own.described().toUtf8());
        all.addData(OwnSettings::names().join(' ').toUtf8());
        QCOMPARE(QString::fromLatin1(all.result().toHex()), QString("426a93993e17572a1c673c7d737febee38020dc17991313c21908b9e8499cc7c"));
    }
};

QTEST_GUILESS_MAIN(OwnSettingsTests)
#include "ownsettings_tests.moc"
