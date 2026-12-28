#include "pipewiremicrophone.h"

#include <QHash>
#include <QSet>
#include <QTimer>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <memory>

// PipeWire's headers are C, with much that C++ compilers warn about.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wextra"
#include <pipewire/impl-module.h>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#pragma GCC diagnostic pop

namespace {

// Omargo's own share of the sound graph is known by this.
constexpr char ours[] = "omargo-";
constexpr char echoFree[] = "omargo-without-echo";
// A ding is over before it would be worth it, and between two songs it stays.
constexpr int playsFor = 400, quietFor = 5000;

// WebRTC's echo canceller, in this process. In monitor mode it listens along
// with the default speakers, so nobody's sound has to take another way.
constexpr char echoArguments[] =
    "{ monitor.mode = true audio.rate = 48000 audio.channels = 1 audio.position = [ MONO ]"
    " library.name = aec/libspa-aec-webrtc"
    " aec.args = { webrtc.high_pass_filter = true webrtc.noise_suppression = false webrtc.gain_control = false }"
    " capture.props = { node.name = omargo-echo-microphone node.passive = true }"
    " sink.props = { node.name = omargo-echo-speakers node.passive = true }"
    " source.props = { node.name = omargo-without-echo node.description = \"Omargo, without echo\""
    " priority.session = 1 priority.driver = 1 } }";

} // namespace

// PipeWire has a thread of its own. What it finds is sent to the thread of this
// object, where everything is decided.
struct PipeWireMicrophone::Private {
    explicit Private(PipeWireMicrophone *q) : q(q) {}

    struct Node {
        Private *d = nullptr;
        uint32_t id = 0;
        pw_proxy *proxy = nullptr;
        bool input = false, aside = false;
        spa_hook listener{};
    };

    bool start();
    void stop();
    void listen(bool withoutEcho);
    void leaveStream();
    void judge();
    void setEcho(bool on);
    void judgeEcho();
    void judgeOthers();
    void dropEcho();
    void changed(uint32_t id, bool input, bool running);
    // Runs it over there, as long as the microphone wasn't closed since.
    template <typename Function> void tell(Function function) {
        QMetaObject::invokeMethod(q, [this, opened = this->opened.load(), function] {
            if (opened == this->opened && loop)
                function();
        }, Qt::QueuedConnection);
    }

    static void onGlobal(void *data, uint32_t id, uint32_t, const char *type, uint32_t, const spa_dict *props);
    static void onGone(void *data, uint32_t id);
    static void onInfo(void *data, const pw_node_info *info);
    static void onError(void *data, uint32_t id, int, int result, const char *);
    static void onState(void *data, pw_stream_state, pw_stream_state state, const char *);
    static void onSound(void *data);

    PipeWireMicrophone *q;
    std::atomic<int> opened = 0; // Goes up with every opening and closing.
    pw_thread_loop *loop = nullptr;
    pw_context *context = nullptr;
    pw_core *core = nullptr;
    pw_registry *registry = nullptr;
    pw_stream *stream = nullptr;
    // Has a connection of its own, and is gone by itself when that breaks.
    std::atomic<pw_impl_module *> echo = nullptr;
    spa_hook coreListener{}, registryListener{}, streamListener{}, echoListener{};
    QHash<uint32_t, Node *> nodes; // Of the other thread, or with the loop locked.

    // Which others record and play. Those that recorded before the user had this
    // opened are no reason to be silent: they know about them.
    QSet<uint32_t> recording, before, playing;
    bool settled = false, elsewhere = false, expected = false, again = false;
    QTimer echoWait;
};

PipeWireMicrophone::PipeWireMicrophone(QObject *parent) : Microphone(parent), d(new Private(this)) {
    d->echoWait.setSingleShot(true);
    connect(&d->echoWait, &QTimer::timeout, this, [this] { d->setEcho(d->expected || !d->playing.isEmpty()); });
}

PipeWireMicrophone::~PipeWireMicrophone() {
    d->stop();
    delete d;
}

bool PipeWireMicrophone::withoutEcho() const { return d->echo; }

bool PipeWireMicrophone::playing() const { return !d->playing.isEmpty(); }

void PipeWireMicrophone::expectSound(bool expected) {
    d->expected = expected;
    if (!expected) {
        d->judgeEcho();
        return;
    }
    d->echoWait.stop();
    d->setEcho(true);
}

void PipeWireMicrophone::open(bool again) {
    if (d->loop)
        return;
    d->again = again;
    if (d->start())
        return;
    d->stop();
    // Not before whoever asked for it is done asking.
    QMetaObject::invokeMethod(this, [this] { emit lost(); }, Qt::QueuedConnection);
}

void PipeWireMicrophone::close() { d->stop(); }

bool PipeWireMicrophone::Private::start() {
    static const bool ready = [] {
        pw_init(nullptr, nullptr);
        return true;
    }();
    Q_UNUSED(ready);
    ++opened;
    settled = elsewhere = false;
    loop = pw_thread_loop_new("omargo-microphone", nullptr);
    if (!loop)
        return false;
    context = pw_context_new(pw_thread_loop_get_loop(loop), pw_properties_new(PW_KEY_APP_NAME, "Omargo", nullptr), 0);
    if (!context || pw_thread_loop_start(loop) != 0)
        return false;

    pw_thread_loop_lock(loop);
    core = pw_context_connect(context, nullptr, 0);
    if (core) {
        static const pw_core_events coreEvents = [] {
            pw_core_events events{};
            events.version = PW_VERSION_CORE_EVENTS;
            events.error = onError;
            // Everything that was there already has been told of by now.
            events.done = [](void *data, uint32_t, int) {
                auto *d = static_cast<Private *>(data);
                d->tell([d] {
                    // Of each of those, whether it is running comes a moment later.
                    QTimer::singleShot(150, d->q, [d, opened = d->opened.load()] {
                        if (opened != d->opened)
                            return;
                        if (d->again)
                            d->before &= d->recording;
                        else
                            d->before = d->recording;
                        d->settled = true;
                        d->judgeOthers();
                    });
                });
            };
            return events;
        }();
        pw_core_add_listener(core, &coreListener, &coreEvents, this);
        registry = pw_core_get_registry(core, PW_VERSION_REGISTRY, 0);
        static const pw_registry_events registryEvents = [] {
            pw_registry_events events{};
            events.version = PW_VERSION_REGISTRY_EVENTS;
            events.global = onGlobal;
            events.global_remove = onGone;
            return events;
        }();
        pw_registry_add_listener(registry, &registryListener, &registryEvents, this);
        pw_core_sync(core, PW_ID_CORE, 0);
        listen(false);
    }
    const bool started = core && stream;
    pw_thread_loop_unlock(loop);
    return started;
}

void PipeWireMicrophone::Private::stop() {
    ++opened;
    echoWait.stop();
    recording.clear();
    playing.clear();
    if (!loop)
        return;
    // Its thread is over after this, so nothing has to be locked any more.
    pw_thread_loop_stop(loop);
    leaveStream();
    dropEcho();
    for (Node *node : std::exchange(nodes, {})) {
        spa_hook_remove(&node->listener);
        pw_proxy_destroy(node->proxy);
        delete node;
    }
    if (registry) {
        spa_hook_remove(&registryListener);
        pw_proxy_destroy(reinterpret_cast<pw_proxy *>(std::exchange(registry, nullptr)));
    }
    if (core) {
        spa_hook_remove(&coreListener);
        pw_core_disconnect(std::exchange(core, nullptr));
    }
    if (context)
        pw_context_destroy(std::exchange(context, nullptr));
    pw_thread_loop_destroy(std::exchange(loop, nullptr));
}

// With the loop locked.
void PipeWireMicrophone::Private::listen(bool withoutEcho) {
    leaveStream();
    pw_properties *properties = pw_properties_new(
        PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Capture", PW_KEY_NODE_NAME, "omargo-microphone",
        PW_KEY_NODE_DESCRIPTION, "Omargo", PW_KEY_NODE_LATENCY, "1920/48000", nullptr);
    if (withoutEcho)
        pw_properties_set(properties, PW_KEY_TARGET_OBJECT, echoFree);
    stream = pw_stream_new(core, "Omargo", properties);
    if (!stream)
        return;
    static const pw_stream_events events = [] {
        pw_stream_events some{};
        some.version = PW_VERSION_STREAM_EVENTS;
        some.state_changed = onState;
        some.process = onSound;
        return some;
    }();
    pw_stream_add_listener(stream, &streamListener, &events, this);

    spa_audio_info_raw wanted{};
    wanted.format = SPA_AUDIO_FORMAT_S16;
    wanted.rate = rate;
    wanted.channels = 1;
    wanted.position[0] = SPA_AUDIO_CHANNEL_MONO;
    uint8_t buffer[1024];
    spa_pod_builder builder{};
    spa_pod_builder_init(&builder, buffer, sizeof buffer);
    const spa_pod *parameters[1] = {spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &wanted)};
    const auto flags = static_cast<pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS);
    if (pw_stream_connect(stream, PW_DIRECTION_INPUT, PW_ID_ANY, flags, parameters, 1) < 0)
        leaveStream();
}

void PipeWireMicrophone::Private::leaveStream() {
    if (!stream)
        return;
    spa_hook_remove(&streamListener);
    pw_stream_destroy(std::exchange(stream, nullptr));
}

void PipeWireMicrophone::Private::setEcho(bool on) {
    if (!loop || on == bool(echo))
        return;
    pw_thread_loop_lock(loop);
    if (on) {
        echo = pw_context_load_module(context, "libpipewire-module-echo-cancel", echoArguments, nullptr);
        static const pw_impl_module_events events = [] {
            pw_impl_module_events some{};
            some.version = PW_VERSION_IMPL_MODULE_EVENTS;
            some.destroy = [](void *data) {
                auto *d = static_cast<Private *>(data);
                spa_hook_remove(&d->echoListener);
                d->echo = nullptr;
            };
            return some;
        }();
        if (echo) {
            pw_impl_module_add_listener(echo, &echoListener, &events, this);
            listen(true);
        }
    } else {
        listen(false);
        dropEcho();
    }
    const bool fine = stream;
    pw_thread_loop_unlock(loop);
    if (!fine) {
        stop();
        emit q->lost();
    }
}

// With the loop locked, or stopped.
void PipeWireMicrophone::Private::dropEcho() {
    if (echo)
        pw_impl_module_destroy(echo);
}

void PipeWireMicrophone::Private::judgeEcho() {
    const bool wanted = expected || !playing.isEmpty();
    if (wanted == bool(echo))
        echoWait.stop();
    else if (!echoWait.isActive())
        echoWait.start(wanted ? playsFor : quietFor);
}

void PipeWireMicrophone::Private::changed(uint32_t id, bool input, bool running) {
    QSet<uint32_t> &some = input ? recording : playing;
    if (running)
        some.insert(id);
    else
        some.remove(id);
    if (!input) {
        judgeEcho();
        return;
    }
    if (!settled)
        return;
    // One that stops and starts again is news.
    before &= recording;
    judgeOthers();
}

void PipeWireMicrophone::Private::judgeOthers() {
    const bool now = !(recording - before).isEmpty();
    if (now == elsewhere)
        return;
    elsewhere = now;
    emit q->shared(now);
}

void PipeWireMicrophone::Private::onGlobal(void *data, uint32_t id, uint32_t, const char *type, uint32_t, const spa_dict *props) {
    auto *d = static_cast<Private *>(data);
    const char *kind = props ? spa_dict_lookup(props, PW_KEY_MEDIA_CLASS) : nullptr;
    if (std::strcmp(type, PW_TYPE_INTERFACE_Node) != 0 || !kind
        || (std::strcmp(kind, "Stream/Input/Audio") != 0 && std::strcmp(kind, "Stream/Output/Audio") != 0))
        return;
    const char *name = spa_dict_lookup(props, PW_KEY_NODE_NAME);
    if (name && std::strncmp(name, ours, sizeof ours - 1) == 0)
        return;
    auto *proxy = static_cast<pw_proxy *>(pw_registry_bind(d->registry, id, type, PW_VERSION_NODE, 0));
    if (!proxy)
        return;
    static const pw_node_events events = [] {
        pw_node_events some{};
        some.version = PW_VERSION_NODE_EVENTS;
        some.info = onInfo;
        return some;
    }();
    auto *node = new Node{d, id, proxy, std::strcmp(kind, "Stream/Input/Audio") == 0, false, {}};
    d->nodes.insert(id, node);
    pw_node_add_listener(reinterpret_cast<pw_node *>(proxy), &node->listener, &events, node);
}

void PipeWireMicrophone::Private::onInfo(void *data, const pw_node_info *info) {
    auto *node = static_cast<Node *>(data);
    // Only what has changed is filled in.
    if (info->change_mask & PW_NODE_CHANGE_MASK_PROPS && info->props) {
        const auto is = [info](const char *key) {
            const char *value = spa_dict_lookup(info->props, key);
            return value && spa_atob(value);
        };
        // A meter in a mixer, and a recording of what the speakers play.
        // Or a filter, such as one that takes the noise out of the microphone and
        // that Omargo itself listens through.
        node->aside = node->input && (is(PW_KEY_STREAM_MONITOR) || is(PW_KEY_STREAM_CAPTURE_SINK) || spa_dict_lookup(info->props, PW_KEY_NODE_LINK_GROUP));
    }
    if (info->change_mask & PW_NODE_CHANGE_MASK_STATE && !node->aside)
        node->d->tell([d = node->d, id = node->id, input = node->input, running = info->state == PW_NODE_STATE_RUNNING] { d->changed(id, input, running); });
}

void PipeWireMicrophone::Private::onGone(void *data, uint32_t id) {
    auto *d = static_cast<Private *>(data);
    Node *node = d->nodes.take(id);
    if (!node)
        return;
    spa_hook_remove(&node->listener);
    pw_proxy_destroy(node->proxy);
    delete node;
    d->tell([d, id] {
        d->changed(id, true, false);
        d->changed(id, false, false);
    });
}

// PipeWire itself went away, or was started again.
void PipeWireMicrophone::Private::onError(void *data, uint32_t id, int, int result, const char *) {
    auto *d = static_cast<Private *>(data);
    if (id == PW_ID_CORE && result == -EPIPE)
        d->tell([d] {
            d->stop();
            emit d->q->lost();
        });
}

void PipeWireMicrophone::Private::onState(void *data, pw_stream_state, pw_stream_state state, const char *) {
    auto *d = static_cast<Private *>(data);
    if (state == PW_STREAM_STATE_ERROR)
        d->tell([d] {
            d->stop();
            emit d->q->lost();
        });
}

void PipeWireMicrophone::Private::onSound(void *data) {
    auto *d = static_cast<Private *>(data);
    pw_buffer *buffer = pw_stream_dequeue_buffer(d->stream);
    if (!buffer)
        return;
    QList<qint16> samples;
    if (const spa_data &from = buffer->buffer->datas[0]; from.data && from.chunk) {
        const uint32_t offset = qMin(from.chunk->offset, from.maxsize), size = qMin(from.chunk->size, from.maxsize - offset);
        samples.resize(size / sizeof(qint16));
        std::memcpy(samples.data(), static_cast<const char *>(from.data) + offset, samples.size() * sizeof(qint16));
    }
    pw_stream_queue_buffer(d->stream, buffer);
    if (!samples.isEmpty())
        d->tell([d, samples] { emit d->q->sound(samples); });
}
