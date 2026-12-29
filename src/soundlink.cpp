#include "soundlink.h"

#ifdef OMARGO_SOUND_LINK

#include <QRandomGenerator>
#include <QThreadPool>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <opus/opus.h>
#include <rtc/rtc.hpp>
#include <thread>

namespace {

constexpr int payload = 111, mostSamples = 5760; // The longest that Opus puts in one packet, 120 ms.
constexpr int quiet = 300; // Breathing and hiss stay below this.
const std::string ourName = "omargo";

} // namespace

// What the threads share. Whoever is still busy with it keeps it, but the
// connection itself goes at one place only: hangUp().
struct SoundLink::Line {
    std::mutex guard;
    SoundLink *owner = nullptr; // Null once nobody wants to hear any more.

    std::shared_ptr<rtc::PeerConnection> peer;
    std::shared_ptr<rtc::Track> track;
    std::shared_ptr<rtc::DataChannel> events;

    std::atomic<bool> listening{false};
    // Only touched where the sound comes in.
    OpusDecoder *decoder = nullptr;
    bool going = false;
    uint32_t next = 0;

    std::thread silence;
    std::condition_variable woken;
    bool over = false;

    ~Line() {
        if (decoder)
            opus_decoder_destroy(decoder);
    }

    template <typename Told> void tell(Told told) {
        const std::lock_guard<std::mutex> held(guard);
        if (SoundLink *to = owner)
            QMetaObject::invokeMethod(to, [to, told] { told(to); }, Qt::QueuedConnection);
    }

    void take(const rtc::binary &packet, uint32_t at) {
        if (!listening) {
            going = false;
            return;
        }
        if (!going)
            opus_decoder_ctl(decoder, OPUS_RESET_STATE);
        // Packets can come late or not at all. The moment of a late one is over,
        // and what was in a few lost ones is guessed at.
        const int32_t missed = going ? int32_t(at - next) : 0;
        if (missed < 0 && missed > -rate)
            return;
        const int one = opus_packet_get_nb_samples(reinterpret_cast<const unsigned char *>(packet.data()), opus_int32(packet.size()), rate);
        if (one <= 0)
            return;
        if (missed > 0 && missed <= rate / 10)
            for (int32_t done = 0; done < missed; done += one)
                decode(nullptr, 0, one);
        decode(reinterpret_cast<const unsigned char *>(packet.data()), opus_int32(packet.size()), mostSamples);
        going = true;
        next = at + uint32_t(one);
    }
    void decode(const unsigned char *data, opus_int32 size, int room) {
        QByteArray samples(room * 2, Qt::Uninitialized);
        auto *first = reinterpret_cast<opus_int16 *>(samples.data());
        const int count = opus_decode(decoder, data, size, first, room, 0);
        if (count <= 0)
            return;
        samples.truncate(count * 2);
        const bool loud = std::any_of(first, first + count, [](opus_int16 one) { return std::abs(int(one)) > quiet; });
        tell([samples, loud](SoundLink *link) { emit link->heard(samples, loud); });
    }

    // Fifty times a second a packet with nothing in it.
    void sendSilence() {
        const rtc::binary nothing{std::byte{0xF8}, std::byte{0xFF}, std::byte{0xFE}};
        const auto begun = std::chrono::steady_clock::now();
        std::unique_lock<std::mutex> held(guard);
        for (int64_t count = 1; !woken.wait_until(held, begun + count * std::chrono::milliseconds(20), [this] { return over; }); ++count) {
            held.unlock();
            try {
                if (track->isOpen())
                    track->sendFrame(nothing, std::chrono::duration<double>(double(count) * 0.02));
            } catch (const std::exception &) {
                // It closed in between, and that is told by itself.
            }
            held.lock();
        }
    }

    // Can take a moment, so not on the thread that everything else is on.
    void hangUp() {
        {
            const std::lock_guard<std::mutex> held(guard);
            over = true;
        }
        woken.notify_all();
        if (silence.joinable())
            silence.join();
        if (track)
            track->resetCallbacks();
        if (events)
            events->resetCallbacks();
        if (peer) {
            peer->resetCallbacks();
            peer->close();
        }
        track.reset();
        events.reset();
        peer.reset();
    }
};

bool SoundLink::isBuiltIn() { return true; }

SoundLink::SoundLink(QObject *parent) : QObject(parent), m_line(std::make_shared<Line>()) { m_line->owner = this; }

SoundLink::~SoundLink() {
    {
        const std::lock_guard<std::mutex> held(m_line->guard);
        m_line->owner = nullptr;
    }
    m_line->listening = false;
    // The application waits for this pool before it ends.
    QThreadPool::globalInstance()->start([line = std::move(m_line)] { line->hangUp(); });
}

void SoundLink::offer() {
    static const bool silent = [] {
        rtc::InitLogger(rtc::LogLevel::None);
        return true;
    }();
    Q_UNUSED(silent);
    int problem = 0;
    m_line->decoder = opus_decoder_create(rate, 1, &problem);
    const std::weak_ptr<Line> weak = m_line;
    try {
        rtc::Configuration how;
        how.disableAutoNegotiation = true;
        const auto peer = m_line->peer = std::make_shared<rtc::PeerConnection>(how);
        peer->onStateChange([weak](rtc::PeerConnection::State state) {
            using State = rtc::PeerConnection::State;
            const auto line = weak.lock();
            if (line && (state == State::Disconnected || state == State::Failed || state == State::Closed))
                line->tell([](SoundLink *link) { emit link->lost(); });
        });
        // Only the whole list of ways to get here is an offer.
        peer->onGatheringStateChange([weak](rtc::PeerConnection::GatheringState state) {
            const auto line = weak.lock();
            if (line && state == rtc::PeerConnection::GatheringState::Complete)
                line->tell([](SoundLink *link) {
                    if (const auto description = link->m_line->peer->localDescription())
                        emit link->offered(QString::fromStdString(std::string(*description)));
                });
        });
        const uint32_t source = QRandomGenerator::global()->bounded(1u, 0x7fffffffu);
        rtc::Description::Audio sound("audio", rtc::Description::Direction::SendRecv);
        sound.addOpusCodec(payload);
        sound.addSSRC(source, ourName);
        const auto track = m_line->track = peer->addTrack(sound);
        const auto going = std::make_shared<rtc::RtpPacketizationConfig>(source, ourName, uint8_t(payload), rtc::OpusRtpPacketizer::DefaultClockRate);
        const auto packets = std::make_shared<rtc::OpusRtpPacketizer>(going);
        packets->addToChain(std::make_shared<rtc::RtcpSrReporter>(going));
        packets->addToChain(std::make_shared<rtc::OpusRtpDepacketizer>());
        track->setMediaHandler(packets);
        track->onFrame([weak](const rtc::binary &packet, const rtc::FrameInfo &about) {
            if (const auto line = weak.lock())
                line->take(packet, about.timestamp);
        });
        // The other side wants to have this, and Codex tells the same.
        m_line->events = peer->createDataChannel("oai-events");
        peer->setLocalDescription();
        m_line->silence = std::thread([line = m_line.get()] { line->sendSilence(); });
    } catch (const std::exception &) {
        QMetaObject::invokeMethod(this, &SoundLink::lost, Qt::QueuedConnection);
    }
}

void SoundLink::accept(const QString &answer) {
    try {
        m_line->peer->setRemoteDescription(rtc::Description(answer.toStdString(), rtc::Description::Type::Answer));
    } catch (const std::exception &) {
        QMetaObject::invokeMethod(this, &SoundLink::lost, Qt::QueuedConnection);
    }
}

void SoundLink::listen(bool on) { m_line->listening = on; }

#else

struct SoundLink::Line {};
bool SoundLink::isBuiltIn() { return false; }
SoundLink::SoundLink(QObject *parent) : QObject(parent) {}
SoundLink::~SoundLink() = default;
void SoundLink::offer() { QMetaObject::invokeMethod(this, &SoundLink::lost, Qt::QueuedConnection); }
void SoundLink::accept(const QString &) {}
void SoundLink::listen(bool) {}

#endif
