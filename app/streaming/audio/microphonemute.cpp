#include "microphonemute.h"
#include <utility>

#ifdef HAVE_PULSE_MICROPHONE
#include <pulse/pulseaudio.h>
#include <unistd.h>
#include <string>
#include <vector>

struct MicrophoneMuteMonitor::Impl
{
    std::function<void(bool)> changed;
    MicrophoneMuteState state;
    pa_threaded_mainloop* loop = nullptr;
    pa_context* context = nullptr;
    uint32_t source = PA_INVALID_INDEX;
    unsigned matches = 0;
    bool querying = false, dirty = false;
    bool sourceKnown = false, sourceMuted = false;
    bool running = false;
    struct Recording { uint32_t source, client; };
    std::vector<Recording> clients;
    size_t nextClient = 0;
    const std::string pid = std::to_string(getpid());

    explicit Impl(std::function<void(bool)> callback) : changed(std::move(callback)) {}

    void report(bool known, bool muted)
    {
        auto change = state.update(true, known, muted);
        if (change != MicrophoneMuteState::None && changed)
            changed(change == MicrophoneMuteState::Muted);
    }

    static bool operation(pa_operation* op)
    {
        if (!op) return false;
        pa_operation_unref(op);
        return true;
    }

    void finish(bool known, bool muted)
    {
        querying = false;
        // A source or routing event arrived during introspection. Discard the
        // stale snapshot and query once more, coalescing any intervening events.
        if (dirty) refresh();
        else report(known, muted);
    }

    static void sourceInfo(pa_context*, const pa_source_info* info, int eol, void* data)
    {
        auto& self = *static_cast<Impl*>(data);
        if (info) { self.sourceKnown = true; self.sourceMuted = info->mute != 0; }
        else if (eol) self.finish(eol > 0 && self.sourceKnown, self.sourceMuted);
    }

    static void clientInfo(pa_context*, const pa_client_info* info, int eol, void* data)
    {
        auto& self = *static_cast<Impl*>(data);
        if (info) {
            const char* pid = pa_proplist_gets(info->proplist, PA_PROP_APPLICATION_PROCESS_ID);
            if (pid && self.pid == pid) {
                ++self.matches;
                self.source = self.clients[self.nextClient].source;
            }
        }
        else if (eol) { ++self.nextClient; self.queryClients(); }
    }

    void queryClients()
    {
        // Native SDL PipeWire streams expose the PID on the owning client,
        // whereas Pulse streams include it on the recording stream itself.
        while (nextClient < clients.size()) {
            if (operation(pa_context_get_client_info(context, clients[nextClient].client, clientInfo, this))) return;
            ++nextClient;
        }
        if (matches == 1 && operation(pa_context_get_source_info_by_index(context, source, sourceInfo, this))) return;
        source = PA_INVALID_INDEX;
        finish(false, false);
    }

    static void recordingInfo(pa_context*, const pa_source_output_info* info, int eol, void* data)
    {
        auto& self = *static_cast<Impl*>(data);
        if (info) {
            const char* pid = pa_proplist_gets(info->proplist, PA_PROP_APPLICATION_PROCESS_ID);
            // Porta owns one SDL recording stream. Follow its actual source,
            // rather than the server default (which can differ after a move,
            // PULSE_SOURCE override or a user routing decision). Ambiguity is
            // treated as unknown instead of guessing another stream's source.
            if (pid && self.pid == pid) {
                ++self.matches;
                self.source = info->source;
            }
            else if (!pid) self.clients.push_back({info->source, info->client});
        }
        else if (eol) {
            if (eol > 0) { self.queryClients(); return; }
            self.source = PA_INVALID_INDEX;
            self.finish(false, false);
        }
    }

    void refresh()
    {
        if (querying) { dirty = true; return; }
        dirty = false;
        querying = true;
        matches = 0;
        clients.clear();
        nextClient = 0;
        sourceKnown = sourceMuted = false;
        source = PA_INVALID_INDEX;
        if (!operation(pa_context_get_source_output_info_list(context, recordingInfo, this))) finish(false, false);
    }

    static void event(pa_context*, pa_subscription_event_type_t type, uint32_t index, void* data)
    {
        auto& self = *static_cast<Impl*>(data);
        const auto facility = type & PA_SUBSCRIPTION_EVENT_FACILITY_MASK;
        if (facility == PA_SUBSCRIPTION_EVENT_SOURCE_OUTPUT ||
                (facility == PA_SUBSCRIPTION_EVENT_SOURCE && (self.querying || index == self.source)))
            self.refresh();
    }

    static void subscribed(pa_context*, int success, void* data)
    {
        if (success) static_cast<Impl*>(data)->refresh();
    }

    static void contextState(pa_context* context, void* data)
    {
        auto& self = *static_cast<Impl*>(data);
        if (pa_context_get_state(context) == PA_CONTEXT_READY) {
            pa_context_set_subscribe_callback(context, event, data);
            // Subscribe before the initial snapshot so startup changes cannot
            // fall between the snapshot and event registration.
            operation(pa_context_subscribe(context, pa_subscription_mask_t(
                PA_SUBSCRIPTION_MASK_SOURCE | PA_SUBSCRIPTION_MASK_SOURCE_OUTPUT), subscribed, data));
        }
        else if (!PA_CONTEXT_IS_GOOD(pa_context_get_state(context))) self.report(false, false);
    }
};
#else
struct MicrophoneMuteMonitor::Impl
{
    explicit Impl(std::function<void(bool)>) {}
};
#endif

MicrophoneMuteMonitor::MicrophoneMuteMonitor(std::function<void(bool)> changed)
    : m_Impl(new Impl(std::move(changed))) {}

MicrophoneMuteMonitor::~MicrophoneMuteMonitor() { stop(); }

void MicrophoneMuteMonitor::start()
{
#ifdef HAVE_PULSE_MICROPHONE
    auto& self = *m_Impl;
    if (self.loop) return;
    self.loop = pa_threaded_mainloop_new();
    if (!self.loop) return;
    self.context = pa_context_new(pa_threaded_mainloop_get_api(self.loop), "Porta microphone mute monitor");
    if (!self.context) { stop(); return; }
    pa_context_set_state_callback(self.context, Impl::contextState, &self);
    if (pa_context_connect(self.context, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) < 0) { stop(); return; }
    self.running = pa_threaded_mainloop_start(self.loop) == 0;
    if (!self.running) stop();
#endif
}

void MicrophoneMuteMonitor::stop()
{
#ifdef HAVE_PULSE_MICROPHONE
    auto& self = *m_Impl;
    if (self.running) { pa_threaded_mainloop_stop(self.loop); self.running = false; }
    if (self.context) {
        pa_context_disconnect(self.context);
        pa_context_unref(self.context);
        self.context = nullptr;
    }
    if (self.loop) { pa_threaded_mainloop_free(self.loop); self.loop = nullptr; }
    self.state.update(false, false, false);
    self.querying = self.dirty = false;
#endif
}
