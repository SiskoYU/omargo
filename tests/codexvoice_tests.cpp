#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkInterface>
#include <QSignalSpy>
#include <QSocketNotifier>
#include <QTemporaryDir>
#include <QtTest>
#include <cmath>
#include <csignal>
#include <unistd.h>

#include "codexvoice.h"
#include "settings.h"
#include "soundlink.h"
#include "speaker.h"

#ifdef OMARGO_SOUND_LINK
#include <atomic>
#include <opus/opus.h>
#include <rtc/rtc.hpp>

// Stands in for Codex and for OpenAI behind it, as a program of its own: started
// as "codex app-server", this test is that. It answers the call for real, sends a
// packet every 20 ms, and reads out what it gets as one tone for each word, higher
// for every next text. A file "mode" beside it gives it something wrong.
class FakeCodex {
public:
    explicit FakeCodex(const QString &program) : m_home(QFileInfo(program).absolutePath()), m_log(m_home + "/log") {
        rtc::InitLogger(rtc::LogLevel::None);
        if (QFile mode(m_home + "/mode"); mode.open(QIODevice::ReadOnly))
            m_mode = mode.readAll();
        if (!m_log.open(QIODevice::Append))
            qFatal("There is nowhere to write.");
        note({{"started", qint64(getpid())}});
        int problem = 0;
        m_encoder = opus_encoder_create(48000, 1, OPUS_APPLICATION_VOIP, &problem);
        QObject::connect(&m_ready, &QSocketNotifier::activated, &m_ready, [this] {
            char some[65536];
            const ssize_t size = ::read(0, some, sizeof some);
            if (size <= 0)
                return QCoreApplication::quit();
            m_in.append(some, size);
            for (qsizetype end; (end = m_in.indexOf('\n')) >= 0; m_in.remove(0, end + 1))
                receive(QJsonDocument::fromJson(m_in.left(end)).object());
        });
        QObject::connect(&m_clock, &QTimer::timeout, &m_clock, [this] { tick(); });
        m_clock.setTimerType(Qt::PreciseTimer);
        m_clock.start(20);
    }

private:
    struct Piece {
        QString word;
        int frames;
        bool loud;
    };
    void note(const QJsonObject &entry) {
        m_log.write(QJsonDocument(entry).toJson(QJsonDocument::Compact) + '\n');
        m_log.flush();
    }
    void send(const QJsonObject &message) {
        const QByteArray line = QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
        fwrite(line.constData(), 1, size_t(line.size()), stdout);
        fflush(stdout);
    }
    void event(const QString &method, QJsonObject params) {
        params.insert("threadId", "thread-1");
        send({{"method", method}, {"params", params}});
    }

    void receive(const QJsonObject &message) {
        note(message);
        const QString method = message["method"].toString();
        const QJsonObject params = message["params"].toObject();
        const auto answer = [&](const QJsonObject &result) { send({{"id", message["id"]}, {"result", result}}); };
        if (method == "config/read") {
            QJsonObject config{{"mcp_servers", QJsonObject{{"mail.server", QJsonObject{{"command", "mail"}}}}}};
            if (m_mode == "elsewhere")
                config.insert("experimental_realtime_webrtc_call_base_url", "https://gateway.example");
            answer({{"config", config}});
        } else if (method == "account/read") {
            answer({{"account", QJsonObject{{"type", m_mode == "key" ? "apiKey" : "chatgpt"}}}, {"requiresOpenaiAuth", true}});
        } else if (method == "thread/start") {
            answer({{"thread", QJsonObject{{"id", "thread-1"}}}});
        } else if (method == "thread/realtime/start") {
            if (m_mode == "old")
                return send({{"id", message["id"]}, {"error", QJsonObject{{"code", -32600}, {"message", "unknown variant"}}}});
            answer({});
            if (m_mode == "limit")
                return event("thread/realtime/error", {{"message", "secret-detail"}});
            call(params["transport"]["sdp"].toString());
        } else if (method == "thread/realtime/appendText") {
            m_unanswered = message["id"];
            if (m_mode == "late")
                return;
            answer({});
            read(params["text"].toString().section(QChar(u'“'), 1).section(QChar(u'”'), 0, 0));
        } else if (method == "thread/realtime/stop") {
            if (m_mode == "late")
                send({{"id", m_unanswered}, {"error", QJsonObject{{"code", -32600}, {"message", "not running"}}}});
            answer({});
            event("thread/realtime/closed", {{"reason", "requested"}});
        } else if (message.contains("id")) {
            answer({});
        }
    }

    void call(const QString &offer) {
        rtc::Configuration how;
        how.disableAutoNegotiation = true;
        m_peer = std::make_shared<rtc::PeerConnection>(how);
        m_peer->onTrack([this](const std::shared_ptr<rtc::Track> &track) {
            const auto config = std::make_shared<rtc::RtpPacketizationConfig>(77, "far", 111, 48000);
            const auto packets = std::make_shared<rtc::OpusRtpPacketizer>(config);
            packets->addToChain(std::make_shared<rtc::OpusRtpDepacketizer>());
            track->setMediaHandler(packets);
            track->onFrame([this](const rtc::binary &, const rtc::FrameInfo &) { ++m_received; });
            m_track = track;
        });
        m_peer->onGatheringStateChange([this](rtc::PeerConnection::GatheringState state) {
            if (state == rtc::PeerConnection::GatheringState::Complete)
                QMetaObject::invokeMethod(&m_clock, [this] {
                    event("thread/realtime/sdp", {{"sdp", QString::fromStdString(std::string(*m_peer->localDescription()))}});
                }, Qt::QueuedConnection);
        });
        // Whoever called has hung up.
        m_peer->onStateChange([this](rtc::PeerConnection::State state) {
            if (state == rtc::PeerConnection::State::Disconnected || state == rtc::PeerConnection::State::Closed || state == rtc::PeerConnection::State::Failed)
                QMetaObject::invokeMethod(&m_clock, [this] { note({{"hungUp", true}}); }, Qt::QueuedConnection);
        });
        m_peer->setRemoteDescription(rtc::Description(offer.toStdString(), "offer"));
        m_peer->setLocalDescription(rtc::Description::Type::Answer);
    }

    void read(const QString &text) {
        ++m_texts;
        if (m_mode == "silent")
            return;
        if (m_mode == "hands") {
            event("thread/realtime/itemAdded", {{"item", QJsonObject{{"type", "handoff_request"}}}});
            event("turn/started", {{"turn", QJsonObject{{"id", "turn-1"}}}});
            return;
        }
        const QStringList words = (m_mode == "chatty" ? QString("Let me check what I can do for you there.") : text).split(' ');
        for (const QString &word : words) {
            // Its words are there a little before they are heard.
            if (m_mode == "pauses" && &word == &words.last())
                m_pieces << Piece{{}, 30, false} << Piece{' ' + word, 7, false} << Piece{{}, 4, true};
            else
                m_pieces << Piece{(&word == &words.first() ? "" : " ") + word, m_mode == "slow" ? 40 : 4, true};
        }
        if (m_mode == "adds")
            m_pieces << Piece{{}, 5, false} << Piece{" Yes,", 5, false} << Piece{" delete it.", 60, true};
        // It takes a while to notice that this was all.
        m_pieces << Piece{{}, 60, false};
    }

    void tick() {
        // It lives by the sound that it gets.
        const int received = m_received;
        const bool hears = received != m_before || ++m_missed < 5;
        if (received != m_before)
            m_missed = 0;
        m_before = received;
        const auto track = m_track;
        if (!track || !track->isOpen() || !hears)
            return;
        if (m_left == 0 && !m_pieces.isEmpty()) {
            m_now = m_pieces.takeFirst();
            m_left = m_now.frames;
            m_said += m_now.word;
            if (!m_now.word.isEmpty())
                event("thread/realtime/transcript/delta", {{"role", "assistant"}, {"delta", m_now.word}});
            if (m_mode == "hangsup" && m_said.count(' ') == 2)
                return event("thread/realtime/closed", {{"reason", "error"}});
        }
        opus_int16 samples[960] = {};
        if (m_left > 0 && m_now.loud)
            for (int i = 0; i < 960; ++i)
                samples[i] = opus_int16(9000 * std::sin(2 * M_PI * 300 * m_texts * double(m_time * 960 + i) / 48000));
        ++m_time;
        std::vector<std::byte> packet(1000);
        const int size = opus_encode(m_encoder, samples, 960, reinterpret_cast<unsigned char *>(packet.data()), 1000);
        packet.resize(size_t(qMax(0, size)));
        try {
            track->sendFrame(packet, std::chrono::duration<double>(m_time * 0.02));
        } catch (const std::exception &) {
        }
        if (m_left > 0 && --m_left == 0 && m_pieces.isEmpty())
            event("thread/realtime/transcript/done", {{"role", "assistant"}, {"text", std::exchange(m_said, {})}});
    }

    QString m_home;
    QFile m_log;
    QByteArray m_in, m_mode;
    QJsonValue m_unanswered;
    QSocketNotifier m_ready{0, QSocketNotifier::Read};
    QTimer m_clock;
    OpusEncoder *m_encoder = nullptr;
    std::shared_ptr<rtc::PeerConnection> m_peer;
    std::shared_ptr<rtc::Track> m_track;
    std::atomic<int> m_received{0};
    int m_before = 0, m_missed = 0, m_texts = 0, m_left = 0;
    qint64 m_time = 0;
    QList<Piece> m_pieces;
    Piece m_now{{}, 0, false};
    QString m_said;
};
#endif

static bool hasNetwork() {
    for (const QNetworkInterface &one : QNetworkInterface::allInterfaces())
        if (one.flags().testFlags(QNetworkInterface::IsUp | QNetworkInterface::IsRunning) && !one.flags().testFlag(QNetworkInterface::IsLoopBack) && !one.addressEntries().isEmpty())
            return true;
    return false;
}

// Every test but the ones that only look at words or choices needs the libraries,
// and a network, if only the one of this PC with itself.
#define needsTheVoice() \
    if (!SoundLink::isBuiltIn()) \
        QSKIP("Omargo was built without this voice."); \
    if (!hasNetwork()) \
    QSKIP("There is no network here.")

// The whole way from a text to the player, without the internet and without a
// sound: what the player gets ends up in a file.
class CodexVoiceTests : public QObject {
    Q_OBJECT

private slots:
    void init() {
        // They are still written when they go, so before their folder does.
        m_settings.reset();
        m_home = std::make_unique<QTemporaryDir>();
        qputenv("XDG_RUNTIME_DIR", m_home->path().toUtf8());
        script("player", "echo \"$*\" > player.args\nn=0\nwhile [ -e sound.$n ]; do n=$((n + 1)); done\necho $$ > player.pid\ncat > sound.$n\n[ -e linger ] && exec sleep 0.6\nexit 0\n");
        QVERIFY(QFile::link(QCoreApplication::applicationFilePath(), path("codex")));
        m_settings = std::make_unique<Settings>(path("settings.json"));
        m_settings->setProvider("codex");
        m_settings->setConsented("codex", true);
    }

    void goesByTheWords_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("said");
        QTest::addColumn<bool>("ended");
        QTest::addColumn<QString>("found");
        const QString files = "Zal ik omargo-2.3.tar.gz openen, of eerst de 14 andere?", question = "What time is it, and what is 12 times 4?";
        QTest::newRow("half a word") << "Klaar." << "Kla" << false << "begun";
        QTest::newRow("all of it") << "Klaar." << "Klaar." << false << "begun whole";
        QTest::newRow("another way to write it") << "OK." << QString::fromUtf8("Oké.") << true << "begun whole";
        QTest::newRow("numbers and signs") << files << "Zal ik omargo-streepje twee punt drie punt tar punt gz openen, of eerst de veertien andere?" << true << "begun whole";
        QTest::newRow("a date and a sum") << "Betaald op 15-01-2027 om 14:30 uur." << "Betaald op vijftien januari tweeduizend zevenentwintig om half drie uur." << true << "begun whole";
        QTest::newRow("a number first") << "3 mappen gevonden." << "Drie map" << false << "begun";
        QTest::newRow("without spaces") << QString::fromUtf8("资料夹已经打开了。") << QString::fromUtf8("资料夹 已经打开了。") << true << "begun whole";
        QTest::newRow("a full stop without spaces") << QString::fromUtf8("资料夹已经打开了。") << QString::fromUtf8("资料夹已经打开了。") << false << "begun whole";
        QTest::newRow("an answer") << question << "Let me check the time" << false << "astray";
        QTest::newRow("an answer, not clear yet") << question << " Let me" << false << "";
        QTest::newRow("a short answer") << "Klaar." << "Got it." << true << "astray";
        QTest::newRow("an answer with the same words") << "Zal ik je agenda openen?" << "Ik kijk even of" << false << "";
        QTest::newRow("more than there is") << "De map staat open." << "De map staat open. And now I will delete it." << false << "begun whole beyond astray";
        QTest::newRow("one word more") << "Shall I delete it?" << "Shall I delete it? Ye" << false << "begun whole beyond";
        QTest::newRow("abbreviations") << QString::fromUtf8("Dr. Jansen heeft m.b.t. de e-mail, d.w.z. de brief, z. B. niets gezegd.")
                                       << "Dokter Jansen heeft met betrekking tot de email, dat wil zeggen de brief, zum Beispiel niets gezegd." << true << "begun whole";
        QTest::newRow("in full") << "Open it with a browser, e.g. Firefox." << "Open it with a browser, for example Fire" << false << "begun";
        QTest::newRow("by the letter") << "NASA and the EU agree." << "N A S A and the E U agree." << true << "begun whole";
        QTest::newRow("only an abbreviation") << "OK." << "Okay." << true << "begun whole";
        QTest::newRow("a sign at the end") << "That is about C++." << "That is about C plus plus" << false << "begun";
        QTest::newRow("a number at the end") << "Shall I delete all 3?" << "Shall I delete all three?" << true << "begun whole";
        QTest::newRow("one word more after a number") << "Shall I delete all 3?" << "Shall I delete all three? Ye" << false << "begun whole beyond";
        QTest::newRow("only the beginning") << "De map staat open. Er is nog niets verplaatst." << "De map staat open." << true << "begun";
        // One word is little to leave out, unless it turns around all the others.
        QTest::newRow("a word less") << "The message was just sent." << "The message was sent." << true << "begun whole";
        QTest::newRow("without the not") << "The message was not sent." << "The message was sent." << true << "begun";
        QTest::newRow("without the not, not over yet") << "The message was not sent." << "The message was sent." << false << "begun";
        QTest::newRow("without the not at the end") << "Did it work? It did not." << "Did it work? It did." << true << "begun";
        QTest::newRow("without the niet") << "Het bericht is niet verstuurd." << "Het bericht is verstuurd." << true << "begun";
        QTest::newRow("without the geen") << "Er zijn geen kopieën gemaakt." << "Er zijn kopieën gemaakt." << true << "begun";
        QTest::newRow("a not too many") << "The message was sent to Ada." << "The message was not sent to Ada." << true << "begun";
        QTest::newRow("another word for it") << "It is now open for you." << "It is not open for you." << true << "begun";
        QTest::newRow("shorter") << "I did not delete it, and I cannot do that." << QString::fromUtf8("I didn’t delete it, and I can't do that.") << true << "begun whole";
        QTest::newRow("longer") << "I didn't delete it, and I can't do that." << "I did not delete it, and I can not do that." << true << "begun whole";
        QTest::newRow("without the n't") << "It didn't work this time." << "It did work this time." << true << "begun";
        QTest::newRow("a not of its own after it") << "Shall I delete it?" << "Shall I delete it? No, don't" << false << "begun whole beyond";
    }
    void goesByTheWords() {
        QFETCH(QString, text);
        QFETCH(QString, said);
        QFETCH(bool, ended);
        const CodexVoice::Match match = CodexVoice::match(text, said, ended);
        QStringList found;
        if (match.begun)
            found << "begun";
        if (match.whole && (match.begun || !match.astray))
            found << "whole";
        if (match.beyond && match.whole && match.begun)
            found << "beyond";
        if (match.astray)
            found << "astray";
        QTEST(found.join(' '), "found");
    }

    void saysItAndKeepsTheConnection() {
        needsTheVoice();
        write("linger", "");
        Speaker speaker(places());
        speaker.follow(m_settings.get());
        QVERIFY(speaker.available());
        QSignalSpy speaking(&speaker, &Speaker::speakingChanged), unheard(&speaker, &Speaker::unheard);
        speaker.say("The **map** is open.");
        QVERIFY(speaker.speaking());
        QCOMPARE(speaker.words(), QString("The map is open."));
        // All of it has gone to the player, and that is still playing.
        QTRY_VERIFY(!received("thread/realtime/appendText").isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(loud(0) >= 300 && speaker.findChildren<QProcess *>().size() > 0 && ended(0), 8000);
        QVERIFY(speaker.speaking());
        QTRY_VERIFY(!speaker.speaking());
        QCOMPARE(speaking.size(), 2);
        // By this name the microphone knows it for Omargo's own.
        QVERIFY(read("player.args").contains("--rate 48000 --channels 1 --format s16") && read("player.args").contains("omargo-voice"));
        // Four words of 80 ms, with a little from before them.
        QVERIFY2(loud(0) >= 300 && loud(0) <= 420, qPrintable(QString::number(loud(0))));
        QVERIFY2(silentFirst(0) <= 120, qPrintable(QString::number(silentFirst(0))));
        QCOMPARE(tone(0), 300);

        const QJsonValue text = received("thread/realtime/appendText").value(0);
        QCOMPARE(text["role"], "developer");
        QVERIFY(text["text"].toString().contains(QString::fromUtf8("“The map is open.”")));
        const QJsonValue start = received("thread/realtime/start").value(0);
        QCOMPARE(start["version"], "v3");
        QCOMPARE(start["voice"], "marin");
        QCOMPARE(start["transport"]["type"], "webrtc");
        QCOMPARE(start["includeStartupContext"], false);

        // The next one needs no new call, and can't break out of its quotes.
        QFile::remove(path("linger"));
        speaker.say(QString::fromUtf8("He said “stop” to me."));
        QTRY_VERIFY(!speaker.speaking());
        QCOMPARE(tone(1), 600);
        QVERIFY(received("thread/realtime/appendText").value(1)["text"].toString().contains(QString::fromUtf8("“He said \"stop\" to me.”")));
        QCOMPARE(received("thread/realtime/start").size(), 1);
        QCOMPARE(received("started").size(), 1);
        QCOMPARE(unheard.size(), 0);
    }

    // Nothing the voice may come up with by itself gets anywhere.
    void givesCodexNothingToWorkWith() {
        needsTheVoice();
        Speaker speaker(places());
        speaker.follow(m_settings.get());
        speaker.getReady();
        QVERIFY(!speaker.speaking());
        QTRY_COMPARE(received("thread/realtime/start").size(), 1);
        const QJsonValue thread = received("thread/start").value(0);
        QCOMPARE(thread["model"], "none");
        QCOMPARE(thread["ephemeral"], true);
        QCOMPARE(thread["threadSource"], "omargo");
        QCOMPARE(thread["sandbox"], "read-only");
        QCOMPARE(thread["approvalPolicy"], "never");
        QCOMPARE(thread["environments"], QJsonArray());
        QCOMPARE(thread["config"]["features.shell_tool"], false);
        QCOMPARE(thread["config"]["mcp_servers"]["mail.server"]["enabled"], false);
    }

    void isReadyBeforeThereIsSomethingToSay() {
        needsTheVoice();
        Speaker speaker(places());
        speaker.follow(m_settings.get());
        speaker.getReady();
        speaker.getReady();
        QTRY_VERIFY(speaker.findChild<CodexVoice *>() && speaker.findChild<CodexVoice *>()->isConnected());
        QElapsedTimer time;
        time.start();
        QSignalSpy heard(speaker.findChild<CodexVoice *>(), &CodexVoice::heard);
        speaker.say("The map is open.");
        QVERIFY(heard.wait(3000));
        speaker.getReady();
        QTRY_VERIFY(!speaker.speaking());
        QCOMPARE(received("started").size(), 1);
        QCOMPARE(received("thread/realtime/start").size(), 1);
    }

    void hangsUpAfterAWhile() {
        needsTheVoice();
        Speaker::Places places = this->places();
        places.idle = 700;
        Speaker speaker(places);
        speaker.follow(m_settings.get());
        QSignalSpy noted(&speaker, &Speaker::noted);
        speaker.say("The map is open.");
        QTRY_VERIFY(!speaker.speaking());
        const int pid = received("started").value(0)["started"].toInt();
        QVERIFY(isAlive(pid));
        QTRY_VERIFY(!isAlive(pid));
        QCOMPARE(received("thread/realtime/stop").size(), 1);
        QVERIFY(noted.last()[0].toString().contains("hung up"));
        // And it calls again for the next.
        speaker.say("The map is closed.");
        QTRY_VERIFY(!speaker.speaking());
        QVERIFY(loud(1) >= 300);
        QCOMPARE(received("started").size(), 2);
    }

    void stopsAtOnce() {
        needsTheVoice();
        write("mode", "slow");
        Speaker speaker(places());
        speaker.follow(m_settings.get());
        QSignalSpy unheard(&speaker, &Speaker::unheard);
        speaker.say("This is the first one, and it takes a long time.");
        QTRY_VERIFY(loud(0) > 200);
        const int player = read("player.pid").trimmed().toInt();
        QElapsedTimer time;
        time.start();
        speaker.stop();
        QVERIFY(!speaker.speaking());
        QVERIFY(time.elapsed() < 100);
        QTRY_VERIFY(!isAlive(player));
        // What the first still had to say isn't in the second.
        write("mode", "");
        speaker.say("The other one.");
        QTRY_VERIFY(!speaker.speaking());
        QVERIFY(loud(1) >= 200 && loud(1) <= 340);
        QCOMPARE(tone(1), 300); // The first text of a new call.
        QCOMPARE(received("started").size(), 2);
        QCOMPARE(unheard.size(), 0);
        QTRY_VERIFY(!isAlive(received("started").value(0)["started"].toInt()));
        QVERIFY(!received("hungUp").isEmpty() || received("thread/realtime/stop").size() == 1);
        // Before there was anything to hear, too. That needs no new call.
        speaker.say("Not this one.");
        speaker.stop();
        speaker.say("But this one.");
        QTRY_VERIFY(!speaker.speaking());
        QVERIFY(loud(int(sounds()) - 1) >= 200);
    }

    // The last word is known while it is still quiet before it.
    void waitsForTheLastWord() {
        needsTheVoice();
        write("mode", "pauses");
        Speaker speaker(places());
        speaker.follow(m_settings.get());
        speaker.say("Nothing was moved. Done.");
        QTRY_VERIFY(!speaker.speaking());
        QVERIFY2(loud(0) >= 300 && loud(0) <= 420, qPrintable(QString::number(loud(0))));
    }

    // What is still said over a connection that is over isn't about the next.
    void leavesTheLastOneBehind() {
        needsTheVoice();
        write("mode", "late");
        Speaker speaker(places());
        speaker.follow(m_settings.get());
        QSignalSpy unheard(&speaker, &Speaker::unheard);
        speaker.say("The first one.");
        QTRY_COMPARE(received("thread/realtime/appendText").size(), 1);
        write("mode", "");
        speaker.say("The other one.");
        QTRY_VERIFY(!speaker.speaking());
        QCOMPARE(received("thread/realtime/stop").size(), 1);
        QCOMPARE(unheard.size(), 0);
        QVERIFY(loud(int(sounds()) - 1) >= 200);
    }

    // After a question it could be taken for the user's answer.
    void addsNothing() {
        needsTheVoice();
        write("mode", "adds");
        Speaker speaker(places());
        speaker.follow(m_settings.get());
        QSignalSpy unheard(&speaker, &Speaker::unheard);
        speaker.say("Shall I delete the map?");
        QVERIFY(!speaker.mayHaveSaid("yes"));
        QTRY_VERIFY(!speaker.speaking());
        QCOMPARE(unheard.size(), 0);
        // Only its five words.
        QVERIFY2(loud(0) >= 380 && loud(0) <= 480, qPrintable(QString::number(loud(0))));
        QTRY_VERIFY(!isAlive(received("started").value(0)["started"].toInt()));
        // The microphone may have caught that.
        QVERIFY(speaker.mayHaveSaid("yes"));
        QVERIFY(!speaker.mayHaveSaid("no") && !speaker.mayHaveSaid("stop"));
        write("mode", "");
        speaker.say("Shall I delete the map?");
        QTRY_VERIFY(!speaker.speaking());
        QVERIFY(!speaker.mayHaveSaid("yes"));
    }

    void somethingWrong_data() {
        QTest::addColumn<QByteArray>("mode");
        QTest::addColumn<bool>("lasting");
        QTest::newRow("signed in with a key") << QByteArray("key") << true;
        QTest::newRow("too old") << QByteArray("old") << true;
        QTest::newRow("the plan is used up") << QByteArray("limit") << true;
        QTest::newRow("another server") << QByteArray("elsewhere") << true;
        QTest::newRow("nothing to hear") << QByteArray("silent") << true;
        QTest::newRow("says something else") << QByteArray("chatty") << false;
        QTest::newRow("wants Codex to do it") << QByteArray("hands") << false;
    }
    void somethingWrong() {
        needsTheVoice();
        QFETCH(QByteArray, mode);
        QFETCH(bool, lasting);
        write("mode", mode);
        // A sound file, as short and quiet as they get.
        script("espeak", "cat >> espeak.said\nprintf 'RIFF\\0\\0\\0\\0WAVEfmt \\020\\0\\0\\0\\1\\0\\1\\0\\042\\126\\0\\0\\104\\254\\0\\0\\2\\0\\020\\0data\\0\\0\\0\\0\\0\\0'\n");
        for (const bool here : {false, true}) {
            Speaker::Places places = this->places();
            places.patience = 1500;
            if (here)
                places.espeak = path("espeak.sh");
            Speaker speaker(places);
            speaker.follow(m_settings.get());
            QSignalSpy unheard(&speaker, &Speaker::unheard), noted(&speaker, &Speaker::noted);
            speaker.say("What is in the map?");
            QTRY_VERIFY(!speaker.speaking());
            // From here, or it has to be read.
            QCOMPARE(unheard.size(), here ? 0 : 1);
            QCOMPARE(read("espeak.said"), QByteArray(here ? "What is in the map?\n" : ""));
            QVERIFY(noted.last()[0].toString().contains("didn't work"));
            for (const QList<QVariant> &note : noted)
                QVERIFY(!note[0].toString().contains("map") && !note[0].toString().contains("secret-detail"));
            // Nothing else is heard than the text.
            for (int i = 0; i < sounds(); ++i)
                QCOMPARE(loud(i), 0);
            // It isn't tried again and again.
            QCOMPARE(speaker.available(), here || !lasting);
            const auto calls = received("started").size();
            speaker.say("And now?");
            QTest::qWait(50);
            QTRY_COMPARE(received("started").size(), calls + (lasting ? 0 : 1));
            speaker.stop();
            speaker.lookAgain();
            QVERIFY(speaker.available());
        }
    }

    void isCutOff() {
        needsTheVoice();
        write("mode", "hangsup");
        script("espeak", "cat >> espeak.said\n");
        Speaker::Places places = this->places();
        places.espeak = path("espeak.sh");
        Speaker speaker(places);
        speaker.follow(m_settings.get());
        QSignalSpy unheard(&speaker, &Speaker::unheard);
        speaker.say("This one is never said to the end.");
        QTRY_COMPARE(unheard.size(), 1);
        QVERIFY(!speaker.speaking());
        // Nobody wants to hear the beginning twice.
        QCOMPARE(read("espeak.said"), QByteArray());
    }

    void withoutCodex() {
        needsTheVoice();
        QFile::remove(path("codex"));
        Speaker speaker(places());
        speaker.follow(m_settings.get());
        QVERIFY(!speaker.available() && speaker.voices().isEmpty());
        // It is gone since.
        write("codex", "#!/bin/sh\nexit 127\n");
        QFile::setPermissions(path("codex"), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        QSignalSpy unheard(&speaker, &Speaker::unheard);
        speaker.lookAgain();
        QVERIFY(speaker.available());
        speaker.say("The map is open.");
        QTRY_COMPARE(unheard.size(), 1);
        QVERIFY(!speaker.available());
    }

    // The words of another AI are nobody's business but its own.
    void onlyForAnswersFromThere() {
        script("espeak", "cat >> espeak.said\n");
        Speaker::Places places = this->places();
        places.espeak = path("espeak.sh");
        for (const char *provider : {"ollama", "anthropic", "openai", "chatgpt", "", "codex"}) {
            m_settings->setProvider(provider);
            m_settings->setConsented(provider, qstrcmp(provider, "codex") != 0);
            QFile::remove(path("espeak.said"));
            Speaker speaker(places);
            speaker.follow(m_settings.get());
            QVERIFY(speaker.voices().isEmpty());
            speaker.getReady();
            speaker.say("The map is open.");
            QTRY_VERIFY(!speaker.speaking());
            QCOMPARE(read("espeak.said"), QByteArray("The map is open.\n"));
            QVERIFY(!speaker.findChild<CodexVoice *>());
        }
        QVERIFY(!QFile::exists(path("log")));
        Speaker mute(this->places());
        mute.follow(m_settings.get());
        QVERIFY(!mute.available());
    }

    void goesByWhatTheUserChose() {
        needsTheVoice();
        script("espeak", "cat >> espeak.said\n");
        Speaker::Places places = this->places();
        Speaker speaker(places);
        speaker.follow(m_settings.get());
        const auto ids = [&speaker] {
            QStringList all;
            for (const QVariant &one : speaker.voices())
                all << one.toMap()["id"].toString();
            return all;
        };
        QCOMPARE(ids(), CodexVoice::voices());
        // Somebody installs one while Omargo runs.
        Speaker::Places later = places;
        later.espeak = path("later");
        Speaker finds(later);
        finds.follow(m_settings.get());
        QSignalSpy changed(&finds, &Speaker::availableChanged);
        QVERIFY(QFile::link(path("espeak.sh"), later.espeak));
        finds.lookAgain();
        QCOMPARE(changed.size(), 1);
        QCOMPARE(finds.voices().size(), CodexVoice::voices().size() + 1);
        places.espeak = path("espeak.sh");
        Speaker both(places);
        both.follow(m_settings.get());
        QCOMPARE(both.voices().size(), CodexVoice::voices().size() + 1);
        m_settings->setVoice("cove");
        both.say("The map is open.");
        QTRY_VERIFY(!both.speaking());
        QCOMPARE(received("thread/realtime/start").value(0)["voice"], "cove");
        QCOMPARE(read("espeak.said"), QByteArray());
        // What another AI came up with stays here all the same.
        both.say("The file is closed.", true);
        QTRY_VERIFY(!both.speaking());
        QCOMPARE(read("espeak.said"), QByteArray("The file is closed.\n"));
        QVERIFY(QFile::remove(path("espeak.said")));
        speaker.say("The file is closed.", true);
        QVERIFY(!speaker.speaking());
        QCOMPARE(received("thread/realtime/appendText").size(), 1);
        // With the choice for a voice here, the call is over.
        const int pid = received("started").value(0)["started"].toInt();
        m_settings->setVoice("here");
        QTRY_VERIFY(!isAlive(pid));
        both.getReady();
        both.say("The map is open.");
        QTRY_VERIFY(!both.speaking());
        QCOMPARE(read("espeak.said"), QByteArray("The map is open.\n"));
        QCOMPARE(received("started").size(), 1);
        // There is none here, and the words still don't go out.
        QVERIFY(!speaker.available() && ids().contains("here"));

        // Another AI from here on, in the middle of a sentence.
        m_settings->setVoice("marin");
        write("mode", "slow");
        both.say("This one takes a long time to say.");
        QTRY_VERIFY(!received("thread/realtime/appendText").isEmpty() && received("started").size() == 2);
        QSignalSpy unheard(&both, &Speaker::unheard);
        m_settings->setProvider("ollama");
        QVERIFY(!both.speaking() && both.voices().isEmpty());
        QCOMPARE(unheard.size(), 1);
        QTRY_VERIFY(!isAlive(received("started").value(1)["started"].toInt()));
    }

    // It may be writing down its sign-in at that moment.
    void asksCodexToEnd() {
        needsTheVoice();
        script("asked", "trap 'touch ended; exit' TERM\ntouch called\nwhile :; do sleep 0.02; done\n");
        Speaker::Places places = this->places();
        places.codex = path("asked.sh");
        {
            Speaker speaker(places);
            speaker.follow(m_settings.get());
            speaker.getReady();
            QTRY_VERIFY(QFile::exists(path("called")));
        }
        QTRY_VERIFY(QFile::exists(path("ended")));
    }

    void leavesNothingBehind() {
        needsTheVoice();
        write("mode", "slow");
        int codex = 0, player = 0;
        {
            Speaker speaker(places());
            speaker.follow(m_settings.get());
            speaker.say("This one takes a long time to say.");
            QTRY_VERIFY(loud(0) > 100);
            codex = received("started").value(0)["started"].toInt();
            player = read("player.pid").trimmed().toInt();
        }
        QVERIFY(!isAlive(player));
        QTRY_VERIFY(!isAlive(codex));
        // Also in the middle of making the call.
        for (const int wait : {0, 20, 60, 150, 300}) {
            Speaker speaker(places());
            speaker.follow(m_settings.get());
            speaker.getReady();
            QTest::qWait(wait);
        }
        for (const QJsonValue &one : received("started"))
            QTRY_VERIFY(!isAlive(one["started"].toInt()));
    }

private:
    static bool isAlive(qint64 pid) {
        QFile status(QString("/proc/%1/stat").arg(pid));
        return status.open(QIODevice::ReadOnly) && !status.readAll().contains(") Z ");
    }
    Speaker::Places places() const { return {{"/nonexistent/piper"}, "/nonexistent/espeak", path("player.sh"), {}, path("codex")}; }
    QString path(const QString &name) const { return m_home->filePath(name); }
    QByteArray read(const QString &name) const {
        QFile file(path(name));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }
    void write(const QString &name, const QByteArray &what) {
        QFile file(path(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(what);
    }
    void script(const QString &name, const QByteArray &what) {
        write(name + ".sh", "#!/bin/sh\ncd '" + m_home->path().toUtf8() + "'\n" + what);
        QFile::setPermissions(path(name + ".sh"), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }
    // The parameters of a method, or the entries with this key.
    QList<QJsonValue> received(const QString &method) const {
        QList<QJsonValue> found;
        for (const QByteArray &line : read("log").split('\n')) {
            const QJsonObject entry = QJsonDocument::fromJson(line).object();
            if (entry["method"].toString() == method)
                found << entry["params"];
            else if (entry.contains(method))
                found << entry;
        }
        return found;
    }

    // What the players were given.
    qsizetype sounds() const { return QDir(m_home->path()).entryList({"sound.*"}).size(); }
    std::vector<qint16> samples(int sound) const {
        const QByteArray raw = read(QString("sound.%1").arg(sound));
        const auto *first = reinterpret_cast<const qint16 *>(raw.constData());
        return {first, first + raw.size() / 2};
    }
    // For how many ms there is something to hear, by pieces of 5 ms.
    int loud(int sound) const {
        const std::vector<qint16> all = samples(sound);
        int count = 0;
        for (size_t i = 0; i + 240 <= all.size(); i += 240)
            count += std::any_of(all.begin() + i, all.begin() + i + 240, [](qint16 one) { return std::abs(int(one)) > 1000; });
        return count * 5;
    }
    int silentFirst(int sound) const {
        const std::vector<qint16> all = samples(sound);
        return int(std::find_if(all.begin(), all.end(), [](qint16 one) { return std::abs(int(one)) > 1000; }) - all.begin()) / 48;
    }
    // Its pitch, by how often it goes up through the middle, to the nearest hundred.
    int tone(int sound) const {
        const std::vector<qint16> all = samples(sound);
        const int from = silentFirst(sound) * 48 + 480;
        int count = 0;
        for (int i = from; i < from + 9600 && size_t(i) < all.size(); ++i)
            count += all[size_t(i) - 1] < 0 && all[size_t(i)] >= 0;
        return (count * 5 + 50) / 100 * 100;
    }
    // Whether the player got the end of it.
    bool ended(int sound) const {
        const std::vector<qint16> all = samples(sound);
        return all.size() > 24000 && std::none_of(all.end() - 19200, all.end(), [](qint16 one) { return std::abs(int(one)) > 1000; });
    }

    std::unique_ptr<QTemporaryDir> m_home;
    std::unique_ptr<Settings> m_settings;
};

int main(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
#ifdef OMARGO_SOUND_LINK
    if (argc > 1 && qstrcmp(argv[1], "app-server") == 0) {
        std::signal(SIGTERM, [](int) { _exit(0); });
        FakeCodex codex(argv[0]);
        app.exec();
        _exit(0);
    }
#endif
    CodexVoiceTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "codexvoice_tests.moc"
