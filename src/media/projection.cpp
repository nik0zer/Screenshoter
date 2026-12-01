#include "projection.hpp"
#include "audio_input.hpp"
#include <algorithm>
#include <charconv>
#include <cstring>
#include <gst/sdp/sdp.h>
#include <gst/video/videooverlay.h>
#include <gst/webrtc/webrtc.h>

namespace {
bool hasElement(const char *name) {
    auto *factory = gst_element_factory_find(name);
    if (!factory)
        return false;
    gst_object_unref(factory);
    return true;
}
void detachAudio(GstElement *pipeline, GstElement *source) {
    gst_element_set_locked_state(source, TRUE);
    gst_element_set_state(source, GST_STATE_NULL);
    auto *out = gst_element_get_static_pad(source, "src");
    auto *in = out ? gst_pad_get_peer(out) : nullptr;
    if (in) {
        auto *mixer = gst_pad_get_parent_element(in);
        gst_pad_unlink(out, in);
        if (mixer) {
            gst_element_release_request_pad(mixer, in);
            gst_object_unref(mixer);
        }
        gst_object_unref(in);
    }
    if (out)
        gst_object_unref(out);
    gst_bin_remove(GST_BIN(pipeline), source);
}
GQuark audioDeviceTag() {
    static GQuark key = g_quark_from_static_string("projection-audio-input");
    return key;
}
void tagAudioElement(const GValue *element, gpointer tag) {
    g_object_set_qdata(G_OBJECT(g_value_get_object(element)), audioDeviceTag(), tag);
}
void adjustBitrate(GstPromise *promise, gpointer userData) {
    auto *encoder = GST_ELEMENT(userData);
    if (gst_promise_wait(promise) == GST_PROMISE_RESULT_REPLIED) {
        const auto *report = gst_promise_get_reply(promise);
        for (int i = 0; report && i < gst_structure_n_fields(report); ++i) {
            auto *field = gst_structure_get_value(report, gst_structure_nth_field_name(report, i));
            if (!GST_VALUE_HOLDS_STRUCTURE(field))
                continue;
            auto *stats = gst_value_get_structure(field);
            gint type;
            if (!gst_structure_get_enum(stats, "type", GST_TYPE_WEBRTC_STATS_TYPE, &type) ||
                type != GST_WEBRTC_STATS_REMOTE_INBOUND_RTP ||
                g_strcmp0(gst_structure_get_string(stats, "kind"), "video") != 0)
                continue;
            double loss = 0, rtt = 0;
            if (!gst_structure_get_double(stats, "fraction-lost", &loss))
                continue;
            gst_structure_get_double(stats, "round-trip-time", &rtt);
            gint rate;
            g_object_get(encoder, "target-bitrate", &rate, nullptr);
            if (loss > 0.03 || rtt > 0.20)
                rate = std::max(600000, rate * 3 / 4);
            else if (loss < 0.01 && rtt < 0.10)
                rate = std::min(6000000, rate + 200000);
            g_object_set(encoder, "target-bitrate", rate, nullptr);
            break;
        }
    }
    gst_promise_unref(promise);
}

void post(GstElement *element, const char *kind, const std::string &data = {}) {
    auto *fields = gst_structure_new("projection-event", "kind", G_TYPE_STRING, kind, "data", G_TYPE_STRING,
                                     data.c_str(), nullptr);
    gst_element_post_message(element, gst_message_new_application(GST_OBJECT(element), fields));
}
void candidate(GstElement *pc, guint line, gchar *value, gpointer) {
    if (value && *value)
        post(pc, "ice", std::to_string(line) + " " + value);
}
void negotiation(GstElement *pc, gpointer) { post(pc, "make-offer"); }
void connectionState(GObject *pc, GParamSpec *, gpointer) {
    GstWebRTCPeerConnectionState state;
    g_object_get(pc, "connection-state", &state, nullptr);
    if (state == GST_WEBRTC_PEER_CONNECTION_STATE_FAILED)
        post(GST_ELEMENT(pc), "error", "WebRTC connection failed");
}
void attachTrack(GstElement *pc, GstPad *pad, gpointer) {
    if (GST_PAD_DIRECTION(pad) != GST_PAD_SRC)
        return;
    GstCaps *caps = gst_pad_get_current_caps(pad);
    if (!caps)
        return;
    const char *media = gst_structure_get_string(gst_caps_get_structure(caps, 0), "media");
    const char *name = g_strcmp0(media, "video") == 0   ? "videoqueue"
                       : g_strcmp0(media, "audio") == 0 ? "audioqueue"
                                                        : nullptr;
    auto *parent = gst_object_get_parent(GST_OBJECT(pc));
    auto *queue = parent && name ? gst_bin_get_by_name(GST_BIN(parent), name) : nullptr;
    if (queue) {
        GstPad *sink = gst_element_get_static_pad(queue, "sink");
        if (gst_pad_link(pad, sink) != GST_PAD_LINK_OK)
            post(pc, "error", "Could not attach incoming track");
        gst_object_unref(sink);
        gst_object_unref(queue);
    }
    if (parent)
        gst_object_unref(parent);
    gst_caps_unref(caps);
}
bool awaitPromise(GstPromise *p, std::string &error) {
    if (gst_promise_wait(p) != GST_PROMISE_RESULT_REPLIED) {
        error = "Media negotiation interrupted";
        return false;
    }
    const auto *fields = gst_promise_get_reply(p);
    if (fields && gst_structure_has_field(fields, "error")) {
        GError *e = nullptr;
        gst_structure_get(fields, "error", G_TYPE_ERROR, &e, nullptr);
        error = e ? e->message : "Media negotiation failed";
        if (e)
            g_error_free(e);
        return false;
    }
    return true;
}
bool setDescription(GstElement *pc, const char *signal, GstWebRTCSessionDescription *desc,
                    std::string &error) {
    GstPromise *p = gst_promise_new();
    g_signal_emit_by_name(pc, signal, desc, p);
    bool ok = awaitPromise(p, error);
    gst_promise_unref(p);
    return ok;
}
unsigned buffers(GstElement *pipeline, const char *name) {
    if (!pipeline)
        return 0;
    auto *sink = gst_bin_get_by_name(GST_BIN(pipeline), name);
    if (!sink)
        return 0;
    GstStructure *stats = nullptr;
    guint64 count = 0;
    g_object_get(sink, "stats", &stats, nullptr);
    if (stats) {
        gst_structure_get_uint64(stats, "rendered", &count);
        gst_structure_free(stats);
    }
    gst_object_unref(sink);
    return static_cast<unsigned>(count);
}
} // namespace

bool Projection::open(bool sender, bool synthetic, uintptr_t videoWindow, std::string &error) {
    close();
    std::string graph = "webrtcbin name=peer bundle-policy=max-bundle latency=50 ";
    if (sender) {
        graph += synthetic ? "videotestsrc is-live=true pattern=ball ! video/x-raw,width=320,height=180 ! "
                           : "appsrc name=desktop is-live=true format=time do-timestamp=true max-buffers=2 "
                             "leaky-type=downstream ! ";
        graph += "queue leaky=downstream max-size-buffers=2 ! videoconvert ! videoscale ! videorate "
                 "drop-only=true ! ";
        graph +=
            synthetic
                ? "video/x-raw,format=I420,framerate=30/1 ! "
                : "video/x-raw,format=I420,width=1920,height=1080,pixel-aspect-ratio=1/1,framerate=30/1 ! ";
        graph += "vp8enc name=encoder deadline=1 cpu-used=8 threads=4 target-bitrate=4000000 "
                 "keyframe-max-dist=60 ! "
                 "rtpvp8pay pt=96 picture-id-mode=15-bit ! "
                 "application/x-rtp,media=video,encoding-name=VP8,payload=96 ! peer. "
                 "audiomixer name=mix ignore-inactive-pads=true ! audioconvert ! audioresample ! "
                 "audio/x-raw,rate=48000,channels=2 ! opusenc bitrate=96000 ! rtpopuspay pt=97 ! "
                 "application/x-rtp,media=audio,encoding-name=OPUS,payload=97 ! peer. ";
        graph += synthetic ? "audiotestsrc is-live=true volume=0.1 ! mix."
                           : "audiotestsrc is-live=true wave=silence ! mix.";
    } else {
        graph += "queue name=videoqueue ! rtpvp8depay ! vp8dec ! videoconvert ! ";
        graph += synthetic ? "fakesink name=videoout sync=false async=false "
                           : "d3d11videosink name=videoout sync=false async=false ";
        graph += "queue name=audioqueue ! rtpopusdepay ! opusdec ! audioconvert ! audioresample ! ";
        graph += synthetic ? "fakesink name=audioout sync=false async=false"
                           : std::string(hasElement("wasapi2sink") ? "wasapi2sink" : "wasapisink") +
                                 " name=audioout sync=true async=false";
    }
    GError *e = nullptr;
    pipeline = gst_parse_launch(graph.c_str(), &e);
    if (e || !pipeline) {
        error = e ? e->message : "Could not create media pipeline";
        if (e)
            g_error_free(e);
        close();
        return false;
    }
    peer = gst_bin_get_by_name(GST_BIN(pipeline), "peer");
    bus = gst_element_get_bus(pipeline);
    if (sender)
        encoder = gst_bin_get_by_name(GST_BIN(pipeline), "encoder");
    g_signal_connect(peer, "on-ice-candidate", G_CALLBACK(candidate), nullptr);
    g_signal_connect(peer, "notify::connection-state", G_CALLBACK(connectionState), nullptr);
    if (sender)
        g_signal_connect(peer, "on-negotiation-needed", G_CALLBACK(negotiation), nullptr);
    else {
        g_signal_connect(peer, "pad-added", G_CALLBACK(attachTrack), nullptr);
        if (!synthetic) {
            auto *sink = gst_bin_get_by_name(GST_BIN(pipeline), "videoout");
            gst_video_overlay_set_window_handle(GST_VIDEO_OVERLAY(sink), videoWindow);
            gst_object_unref(sink);
        }
    }
    if (gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        error = "Could not start media devices";
        close();
        return false;
    }
    if (sender && !synthetic) {
        auto *input = gst_bin_get_by_name(GST_BIN(pipeline), "desktop");
        bool ok = desktop.start(input, error);
        gst_object_unref(input);
        if (!ok) {
            close();
            return false;
        }
    }
    return true;
}
GstElement *createProjectionAudioInput(bool loopback, GError **error) {
    std::string desc = hasElement("wasapi2src") ? "wasapi2src" : "wasapisrc";
    if (loopback)
        desc += " loopback=true";
    desc += " ! queue leaky=downstream max-size-time=100000000 ! audioconvert ! audioresample ! "
            "audio/x-raw,rate=48000,channels=2 ! volume volume=0.65";
    return gst_parse_bin_from_description(desc.c_str(), TRUE, error);
}
void Projection::openAudioInput(AudioInput &source) {
    GError *e = nullptr;
    auto *input = createProjectionAudioInput(source.device == AudioDeviceChanges::playback, &e);
    if (e || !input) {
        if (input)
            gst_object_unref(input);
        if (e)
            g_error_free(e);
        audioInputFailed(source);
        return;
    }
    gst_object_set_name(GST_OBJECT(input), source.name);
    auto tag = GUINT_TO_POINTER(source.device);
    g_object_set_qdata(G_OBJECT(input), audioDeviceTag(), tag);
    auto *elements = gst_bin_iterate_recurse(GST_BIN(input));
    gst_iterator_foreach(elements, tagAudioElement, tag);
    gst_iterator_free(elements);
    if (!gst_bin_add(GST_BIN(pipeline), input)) {
        gst_object_unref(input);
        audioInputFailed(source);
        return;
    }
    source.bin = input;
    auto *mix = gst_bin_get_by_name(GST_BIN(pipeline), "mix");
    bool ok = gst_element_link(input, mix) && gst_element_sync_state_with_parent(input);
    gst_object_unref(mix);
    if (!ok)
        audioInputFailed(source);
    else
        source.openedAt = g_get_monotonic_time();
}
void Projection::audioInputFailed(AudioInput &source) {
    if (source.bin)
        detachAudio(pipeline, source.bin);
    source.bin = nullptr;
    ++source.failures;
    // A newly selected endpoint can be announced before WASAPI can open it.
    // A later device change always starts a fresh series of attempts.
    if (source.failures <= 3)
        source.reopenAt = g_get_monotonic_time() + (G_USEC_PER_SEC << (source.failures - 1));
    else
        source.reopenAt = 0;
    if (source.failures == 1) {
        post(peer, "warning", std::string(source.name) + " unavailable");
        audioWarning = true;
    }
}
void Projection::updateAudioInputs() {
    const gint64 now = g_get_monotonic_time();
    const unsigned changed = audioDevices.take();
    for (auto &source : audioInputs) {
        if (changed & source.device) {
            source.failures = 0;
            source.reopenAt = now + 500 * G_TIME_SPAN_MILLISECOND;
        }
        if (source.reopenAt && now >= source.reopenAt) {
            source.reopenAt = 0;
            if (source.bin) {
                detachAudio(pipeline, source.bin);
                source.bin = nullptr;
            }
            openAudioInput(source);
        }
    }
    for (auto &source : audioInputs)
        if (source.bin && now - source.openedAt >= 2 * G_USEC_PER_SEC)
            source.failures = 0;
    if (audioWarning && audioInputs[0].bin && audioInputs[1].bin &&
        !audioInputs[0].failures && !audioInputs[1].failures) {
        post(peer, "audio-restored");
        audioWarning = false;
    }
}
bool Projection::description(bool offer, std::string &text, std::string &error) {
    auto *p = gst_promise_new();
    g_signal_emit_by_name(peer, offer ? "create-offer" : "create-answer", nullptr, p);
    bool ok = awaitPromise(p, error);
    GstWebRTCSessionDescription *desc = nullptr;
    if (ok)
        gst_structure_get(gst_promise_get_reply(p), offer ? "offer" : "answer",
                          GST_TYPE_WEBRTC_SESSION_DESCRIPTION, &desc, nullptr);
    gst_promise_unref(p);
    if (!desc) {
        if (error.empty())
            error = "Empty local session description";
        return false;
    }
    ok = setDescription(peer, "set-local-description", desc, error);
    if (ok) {
        gchar *s = gst_sdp_message_as_text(desc->sdp);
        text = s;
        g_free(s);
    }
    gst_webrtc_session_description_free(desc);
    return ok;
}
bool Projection::receive(const std::string &type, const std::string &data, std::string &error) {
    if (!peer) {
        error = "Projection is idle";
        return false;
    }
    if (type == "ice") {
        auto pos = data.find(' ');
        unsigned line = 0;
        if (pos == std::string::npos ||
            std::from_chars(data.data(), data.data() + pos, line).ec != std::errc{} || line > 16 ||
            data.size() > 4096) {
            error = "Invalid ICE candidate";
            return false;
        }
        auto value = data.substr(pos + 1);
        if (hasRemote)
            g_signal_emit_by_name(peer, "add-ice-candidate", line, value.c_str());
        else if (pendingIce.size() < 128)
            pendingIce.emplace_back(line, value);
        else {
            error = "Too many ICE candidates";
            return false;
        }
        return true;
    }
    if (type != "offer" && type != "answer") {
        error = "Unexpected media command";
        return false;
    }
    GstSDPMessage *sdp = nullptr;
    if (gst_sdp_message_new_from_text(data.c_str(), &sdp) != GST_SDP_OK) {
        error = "Invalid SDP";
        return false;
    }
    auto *desc = gst_webrtc_session_description_new(
        type == "offer" ? GST_WEBRTC_SDP_TYPE_OFFER : GST_WEBRTC_SDP_TYPE_ANSWER, sdp);
    bool ok = setDescription(peer, "set-remote-description", desc, error);
    gst_webrtc_session_description_free(desc);
    if (!ok)
        return false;
    hasRemote = true;
    for (auto &item : pendingIce)
        g_signal_emit_by_name(peer, "add-ice-candidate", item.first, item.second.c_str());
    pendingIce.clear();
    if (type == "offer") {
        std::string answer;
        if (!description(false, answer, error))
            return false;
        post(peer, "answer", answer);
    }
    return true;
}
void Projection::poll(const Notify &notify) {
    if (encoder && hasRemote && g_get_monotonic_time() >= nextStats) {
        nextStats = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
        auto *promise =
            gst_promise_new_with_change_func(adjustBitrate, gst_object_ref(encoder), gst_object_unref);
        g_signal_emit_by_name(peer, "get-stats", nullptr, promise);
    }
    while (bus) {
        GstMessage *msg = gst_bus_pop(bus);
        if (!msg)
            break;
        std::string kind, data;
        if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_APPLICATION) {
            const auto *fields = gst_message_get_structure(msg);
            if (gst_structure_has_name(fields, "projection-capture-ready") && !audioStarted) {
                audioStarted = true;
                audioDevices.start();
                for (auto &source : audioInputs)
                    openAudioInput(source);
            } else if (gst_structure_has_name(fields, "projection-event")) {
                kind = gst_structure_get_string(fields, "kind");
                data = gst_structure_get_string(fields, "data");
                if (kind == "make-offer")
                    kind = description(true, data, data) ? "offer" : "error";
            }
        } else if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_LATENCY) {
            gst_bin_recalculate_latency(GST_BIN(pipeline));
        } else if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_ERROR) {
            GError *err = nullptr;
            gst_message_parse_error(msg, &err, nullptr);
            kind = "error";
            data = err ? err->message : "Media device error";
            if (err)
                g_error_free(err);
            auto *origin = GST_MESSAGE_SRC(msg);
            unsigned tag = origin ? GPOINTER_TO_UINT(g_object_get_qdata(G_OBJECT(origin), audioDeviceTag())) : 0;
            for (auto &source : audioInputs) {
                if (source.bin && origin && (origin == GST_OBJECT(source.bin) ||
                    gst_object_has_as_ancestor(origin, GST_OBJECT(source.bin)))) {
                    audioInputFailed(source);
                    kind.clear();
                    break;
                }
            }
            // WASAPI and its queue can both post errors for an already retired input.
            if (tag)
                kind.clear();
        }
        gst_message_unref(msg);
        if (!kind.empty())
            notify(kind, data);
    }
    if (audioStarted)
        updateAudioInputs();
}
void Projection::close() {
    audioDevices.stop();
    audioStarted = false;
    audioWarning = false;
    for (auto &source : audioInputs) {
        source.bin = nullptr;
        source.reopenAt = 0;
        source.failures = 0;
    }
    desktop.stop();
    if (pipeline)
        gst_element_set_state(pipeline, GST_STATE_NULL);
    if (encoder)
        gst_object_unref(encoder);
    encoder = nullptr;
    nextStats = 0;
    if (bus)
        gst_object_unref(bus);
    if (peer)
        gst_object_unref(peer);
    if (pipeline)
        gst_object_unref(pipeline);
    pipeline = nullptr;
    peer = nullptr;
    bus = nullptr;
    hasRemote = false;
    pendingIce.clear();
}
unsigned Projection::videoFrames() const { return buffers(pipeline, "videoout"); }
unsigned Projection::audioBuffers() const { return buffers(pipeline, "audioout"); }
