// Linked with app objects (excluding main.o); compile with -fno-access-control
// for direct queue assertions, and run with QT_QPA_PLATFORM=offscreen SDL_VIDEODRIVER=dummy.
#include <QGuiApplication>
#include <QAtomicInt>
#include <functional>
#include <cassert>
#include <iostream>
#include "../app/streaming/session.h"
#include "../app/streaming/video/ffmpeg-renderers/pacer/pacer.h"
QAtomicInt g_AsyncLoggingEnabled;

class Renderer : public IFFmpegRenderer {
public:
    Renderer() : IFFmpegRenderer(RendererType::Unknown) {}
    bool initialize(PDECODER_PARAMETERS) override { return true; }
    bool prepareDecoderContext(AVCodecContext*, AVDictionary**) override { return true; }
    void renderFrame(AVFrame* frame) override { last = frame->pts; if (onRender) onRender(); }
    bool isRenderThreadSupported() override { return false; }
    bool isPixelFormatSupported(int, AVPixelFormat) override { return true; }
    AVPixelFormat getPreferredPixelFormat(int) override { return AV_PIX_FMT_NV12; }
    std::function<void()> onRender;
    int last = 0;
};
class Vsync : public IVsyncSource {
    bool initialize(SDL_Window*, int) override { return true; }
    bool isAsync() override { return true; }
};
static AVFrame* frame(int id) {
    auto frame = av_frame_alloc(); frame->pts = id; frame->pkt_dts = LiGetMicroseconds(); return frame;
}
int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    assert(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) == 0);
    auto window = SDL_CreateWindow("Test", 0, 0, 1280, 720, SDL_WINDOW_HIDDEN);
    assert(window);
    NvApp nvapp; Session session(nullptr, nvapp); Session::s_ActiveSession = &session;
    Renderer renderer; VIDEO_STATS stats = {}; SessionLatencyStats latency;
    // Exercise the shared recorder after RTT sampling. A stale Pacer object
    // built before the RTT fields existed treats these bytes as its mutex.
    latency.networkRtt(3, 1);
    {
        Pacer pacer(&renderer, &stats, &latency);
        assert(pacer.initialize(window, 120, false));
        SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
        pacer.submitFrame(frame(1)); pacer.submitFrame(frame(2)); pacer.submitFrame(frame(3));
        assert(pacer.m_RenderQueue.size() == 1 && pacer.m_RenderQueue.head()->pts == 3);
        assert(stats.pacerDroppedFrames == 2);
        SDL_Event event; int notifications = 0;
        while (SDL_PollEvent(&event)) if (event.type == SDL_USEREVENT) notifications++;
        assert(notifications == 1);
        renderer.onRender = [&] { pacer.submitFrame(frame(4)); };
        pacer.renderOnMainThread();
        assert(renderer.last == 3);
        assert(pacer.m_RenderQueue.size() == 1 && pacer.m_RenderQueue.head()->pts == 4);
        renderer.onRender = {};
        pacer.renderOnMainThread();
        assert(renderer.last == 4 && pacer.m_RenderQueue.isEmpty());

        // Consume the pending SDL notification while the evicted frame is freed.
        // This used to observe an empty queue and strand the replacement frame.
        SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
        bool freed = false;
        std::function<void()> onFree = [&] {
            SDL_Event ready;
            assert(SDL_PeepEvents(&ready, 1, SDL_GETEVENT, SDL_USEREVENT, SDL_USEREVENT) == 1);
            pacer.renderOnMainThread();
            assert(renderer.last == 11);
            freed = true;
        };
        auto old = frame(10);
        auto data = static_cast<uint8_t*>(av_malloc(1));
        assert(data);
        old->buf[0] = av_buffer_create(data, 1, [](void* opaque, uint8_t* bytes) {
            (*static_cast<std::function<void()>*>(opaque))();
            av_free(bytes);
        }, &onFree, 0);
        assert(old->buf[0]);
        pacer.submitFrame(old);
        pacer.submitFrame(frame(11));
        assert(freed && pacer.m_RenderQueue.isEmpty());
        assert(SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_USEREVENT, SDL_USEREVENT) == 0);
    }
    const auto summary = latency.summary("test", "test", 0, 0);
    assert(summary["network_rtt_ms"].toInt() == 3);
    assert(summary["network_rtt_variance_ms"].toInt() == 1);
    stats = {};
    {
        Pacer paced(&renderer, &stats);
        assert(paced.initialize(window, 120, false));
        paced.m_VsyncSource = new Vsync;
        for (int i = 1; i <= 5; i++) paced.submitFrame(frame(i));
        assert(paced.m_PacingQueue.size() == 3 && paced.m_PacingQueue.head()->pts == 3);
        assert(stats.pacerDroppedFrames == 2);
        SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
        // Async V-sync can enqueue several frames before the main thread runs.
        while (!paced.m_PacingQueue.isEmpty()) { auto old = paced.m_PacingQueue.dequeue(); av_frame_free(&old); }
        paced.m_RenderQueueHistory.enqueue(0);
        for (int i = 6; i <= 8; i++) { paced.submitFrame(frame(i)); paced.handleVsync(0); }
        assert(paced.m_RenderQueue.size() == 3);
        SDL_Event event; int notifications = 0;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_USEREVENT) {
                notifications++;
                paced.renderOnMainThread();
            }
        }
        assert(notifications == 3 && renderer.last == 8 && paced.m_RenderQueue.isEmpty());
    }
    Session::s_ActiveSession = nullptr;
    SDL_DestroyWindow(window);
    std::cout << "Pacer newest-frame replacement, notification coalescing, arrival during render and paced capacity passed\n";
}
