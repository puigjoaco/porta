#pragma once

// Diagnostic only. All clocks below are LiGetMicroseconds() on the client.
// No singleton, thread, allocation, readback or file access occurs when unset.
#include <Limelight.h>
#include <SDL.h>
extern "C" {
#include <libavutil/frame.h>
#include <libavutil/dict.h>
}
#include <chrono>
#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <random>
#include <thread>

namespace LatencyProbe {
inline bool enabled()
{
    static const bool value = [] { const char* p = std::getenv("PORTA_LATENCY_PROBE"); return p && *p; }();
    return value;
}

inline void decoded(AVFrame* frame, const DECODE_UNIT& du)
{
    av_dict_set_int(&frame->metadata, "porta.probe.decode", LiGetMicroseconds(), 0);
    av_dict_set_int(&frame->metadata, "porta.probe.enqueue", du.enqueueTimeUs, 0);
    av_dict_set_int(&frame->metadata, "porta.probe.receive", du.receiveTimeUs, 0);
    av_dict_set_int(&frame->metadata, "porta.probe.frame", du.frameNumber, 0);
}

inline uint64_t field(AVFrame* frame, const char* key)
{
    auto* entry = av_dict_get(frame->metadata, key, nullptr, 0);
    return entry ? std::strtoull(entry->value, nullptr, 10) : 0;
}

// Only the worker sends input; only the EGL render thread observes responses.
// One outstanding event, timeout is fatal, and every response must carry the
// exact sequence marker. The harness independently checks host event order.
class Probe {
public:
    static Probe& instance() { static Probe probe; return probe; }

    void start()
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (m_Thread.joinable()) return;
        m_File = std::fopen(std::getenv("PORTA_LATENCY_PROBE"), "w");
        if (!m_File) { SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Cannot open latency probe CSV"); return; }
        std::fprintf(m_File, "event,variant,status,send_us,send_return_us,receive_us,enqueue_us,decode_us,render_start_us,read_start_us,render_complete_us,swap_return_us,frame,marker,read_us,swap_us\n");
        const char* count = std::getenv("PORTA_LATENCY_PROBE_EVENTS");
        m_Limit = count ? std::max(1, std::atoi(count)) : 600;
        m_Stop = false;
        m_Ready = m_Pending = false;
        m_Event = 0;
        m_Thread = std::thread([this] { run(); });
    }

    void stop()
    {
        { std::lock_guard<std::mutex> lock(m_Mutex); m_Stop = true; m_Condition.notify_all(); }
        if (m_Thread.joinable()) m_Thread.join();
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (m_File) { std::fclose(m_File); m_File = nullptr; }
    }

    void rendered(AVFrame* frame, uint32_t marker, uint64_t renderStart,
                  uint64_t readStart, uint64_t readEnd, uint64_t swapStart, uint64_t swapEnd)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (!m_File || m_Stop) return;
        // 16-bit magic plus 16-bit sequence, encoded as 32 grayscale bands.
        // This rejects startup UI, fades, stale frames and unrelated changes.
        if ((marker >> 16) != 0xc35a) return;
        const int sequence = marker & 0xffff;
        if (!m_Pending) {
            if (sequence == 0 && !m_Ready) {
                m_Ready = true;
                m_Condition.notify_all();
            }
            return;
        }
        if (sequence != m_Event) return;
        const uint64_t decode = field(frame, "porta.probe.decode");
        if (decode < m_Send || !decode) return;
        std::fprintf(m_File, "%d,%s,ok,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%u,%llu,%llu\n",
                     m_Event, variant(), u(m_Send), u(m_SendReturn),
                     u(field(frame, "porta.probe.receive")), u(field(frame, "porta.probe.enqueue")),
                     u(decode), u(renderStart), u(readStart), u(readEnd), u(swapEnd),
                     u(field(frame, "porta.probe.frame")), marker, u(readEnd-readStart), u(swapEnd-swapStart));
        std::fflush(m_File);
        m_Pending = false;
        m_Condition.notify_all();
    }

private:
    static unsigned long long u(uint64_t v) { return static_cast<unsigned long long>(v); }
    const char* variant() const { return m_Event % 3 == 1 ? "keyboard" : m_Event % 3 == 2 ? "click" : "move"; }
    bool wait(std::unique_lock<std::mutex>& lock, int ms)
    {
        return m_Condition.wait_for(lock, std::chrono::milliseconds(ms), [this] { return m_Stop; });
    }
    void run()
    {
        std::unique_lock<std::mutex> lock(m_Mutex);
        if (std::getenv("PORTA_LATENCY_PROBE_PASSIVE")) {
            wait(lock, 60000);
            return;
        }
        // Codec probing and host initialization can outlast a fixed startup
        // delay. Warm up only after an actual source marker has been rendered.
        if (!m_Condition.wait_for(lock, std::chrono::seconds(60), [this] { return m_Ready || m_Stop; })) {
            fail("no_marker"); return;
        }
        if (m_Stop) return;
        // Warm up decoder/rendering and let the private app acquire focus.
        if (wait(lock, 10000)) return;
        // Position for click testing; the app ignores this upper-half move.
        LiSendMousePositionEvent(500, 250, 1000, 1000);
        LiSendMouseButtonEvent(BUTTON_ACTION_PRESS, BUTTON_LEFT);
        LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_LEFT);
        if (wait(lock, 1000)) return;
        std::mt19937 random(0x504f5254);
        std::uniform_int_distribution<int> delay(83, 197);
        for (m_Event = 1; m_Event <= m_Limit && !m_Stop; ++m_Event) {
            if (wait(lock, delay(random))) return;
            m_Pending = true;
            m_Send = LiGetMicroseconds();
            int rc;
            if (m_Event % 3 == 1) {
                rc = LiSendKeyboardEvent2(short(0x8077), KEY_ACTION_DOWN, 0, 0); // F8, normal SDL path format
                LiSendKeyboardEvent2(short(0x8077), KEY_ACTION_UP, 0, 0);
            } else if (m_Event % 3 == 2) {
                rc = LiSendMouseButtonEvent(BUTTON_ACTION_PRESS, BUTTON_LEFT);
                LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_LEFT);
            } else {
                rc = LiSendMousePositionEvent((m_Event / 3) % 2 ? 350 : 650, 750, 1000, 1000);
            }
            m_SendReturn = LiGetMicroseconds();
            if (rc != 0) { fail("send_error"); return; }
            if (!m_Condition.wait_for(lock, std::chrono::seconds(3), [this] { return !m_Pending || m_Stop; })) {
                fail("timeout"); return;
            }
        }
        SDL_Event quit{}; quit.type = SDL_QUIT; SDL_PushEvent(&quit);
    }
    void fail(const char* reason)
    {
        std::fprintf(m_File, "%d,%s,%s,%llu,%llu,,,,,,,,,,,\n", m_Event, variant(), reason, u(m_Send), u(m_SendReturn));
        std::fflush(m_File);
        SDL_Event quit{}; quit.type = SDL_QUIT; SDL_PushEvent(&quit);
    }
    std::mutex m_Mutex;
    std::condition_variable m_Condition;
    std::thread m_Thread;
    FILE* m_File = nullptr;
    bool m_Stop = false, m_Ready = false, m_Pending = false;
    int m_Event = 0, m_Limit = 0;
    uint64_t m_Send = 0, m_SendReturn = 0;
};

class Run {
public:
    Run() { if (enabled()) Probe::instance().start(); }
    ~Run() { if (enabled()) Probe::instance().stop(); }
};
}
