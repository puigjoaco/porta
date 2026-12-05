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

// Like EglImageFactory::exportVAImages(): every render chains a new export onto
// the rendered frame's opaque_ref, released when that frame is freed.
static int g_LiveExports = 0;
static void freeExport(void* chained, uint8_t* data) {
    g_LiveExports--;
    av_free(data);
    av_buffer_unref(reinterpret_cast<AVBufferRef**>(&chained));
}

class Renderer : public IFFmpegRenderer {
public:
    Renderer() : IFFmpegRenderer(RendererType::Unknown) {}
    bool initialize(PDECODER_PARAMETERS) override { return true; }
    bool prepareDecoderContext(AVCodecContext*, AVDictionary**) override { return true; }
    void renderFrame(AVFrame* frame) override {
        last = frame->pts; renders++;
        if (chainExports) {
            g_LiveExports++;
            frame->opaque_ref = av_buffer_create(static_cast<uint8_t*>(av_malloc(1)), 1, freeExport,
                                                 frame->opaque_ref, AV_BUFFER_FLAG_READONLY);
        }
        if (onRender) onRender();
    }
    bool chainExports = false;
    void notifyOverlayUpdated(Overlay::OverlayType) override { overlayUpdates++; }
    bool isRenderThreadSupported() override { return false; }
    bool isPixelFormatSupported(int, AVPixelFormat) override { return true; }
    AVPixelFormat getPreferredPixelFormat(int) override { return AV_PIX_FMT_NV12; }
    std::function<void()> onRender;
    int last = 0;
    int renders = 0;
    int overlayUpdates = 0;
};
class Vsync : public IVsyncSource {
    bool initialize(SDL_Window*, int) override { return true; }
    bool isAsync() override { return true; }
};
static AVFrame* frame(int id) {
    auto frame = av_frame_alloc(); frame->pts = id; frame->pkt_dts = LiGetMicroseconds(); return frame;
}
// Decoded frames own a buffer reference, which an idle redraw clones.
static AVFrame* decodedFrame(int id) {
    auto result = frame(id);
    result->buf[0] = av_buffer_alloc(1);
    assert(result->buf[0]);
    result->data[0] = result->buf[0]->data;
    return result;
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
    {
        // Static-idle host: no frames arrive for an unchanged screen, so overlay
        // and window changes must redraw the last frame once the stream is idle.
        VIDEO_STATS idleStats = {};
        Pacer pacer(&renderer, &idleStats);
        assert(pacer.initialize(window, 120, false));
        SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);

        // LiGetMicroseconds() counts from process start; get past one idle period.
        while (LiGetMicroseconds() <= 2 * PACER_REDRAW_IDLE_US) SDL_Delay(10);

        // Nothing rendered yet: a redraw has no picture and does nothing.
        pacer.m_LastSubmitUs = 0;
        pacer.requestRedraw();
        int before = renderer.renders;
        pacer.renderOnMainThread();
        assert(renderer.renders == before && !pacer.m_RedrawRequested);

        pacer.submitFrame(decodedFrame(20));
        pacer.renderOnMainThread();
        assert(renderer.last == 20 && idleStats.renderedFrames == 1);

        // Overlay updates reach the renderer through the Pacer.
        assert(Session::get()->getOverlayManager().m_Renderer == &pacer);
        const int updates = renderer.overlayUpdates;
        pacer.notifyOverlayUpdated(Overlay::OverlayNotice);
        assert(renderer.overlayUpdates == updates + 1 && pacer.m_RedrawRequested);

        // Video is still flowing: wait for the next real frame instead.
        before = renderer.renders;
        pacer.renderOnMainThread();
        assert(renderer.renders == before && pacer.m_RedrawRequested);

        // A real frame arriving first carries the change; the redraw is dropped.
        pacer.submitFrame(decodedFrame(21));
        pacer.renderOnMainThread();
        assert(renderer.last == 21 && renderer.renders == before + 1 && !pacer.m_RedrawRequested);

        // Idle stream: the last frame is drawn again and not counted as video.
        pacer.requestRedraw();
        pacer.m_LastSubmitUs = LiGetMicroseconds() - PACER_REDRAW_IDLE_US - 1;
        before = renderer.renders;
        pacer.renderOnMainThread();
        assert(renderer.renders == before + 1 && renderer.last == 21);
        assert(idleStats.renderedFrames == 2 && !pacer.m_RedrawRequested);

        // A redraw is one render, not a loop.
        pacer.renderOnMainThread();
        assert(renderer.renders == before + 1);

        // Repeated redraws (chip animation, resizes) must not keep every
        // earlier per-render export alive until video resumes.
        renderer.chainExports = true;
        pacer.submitFrame(decodedFrame(22));
        pacer.renderOnMainThread();
        assert(renderer.last == 22 && g_LiveExports == 1);
        for (int i = 0; i < 50; i++) {
            pacer.requestRedraw();
            pacer.m_LastSubmitUs = LiGetMicroseconds() - PACER_REDRAW_IDLE_US - 1;
            pacer.renderOnMainThread();
            assert(renderer.last == 22);
            assert(g_LiveExports <= 2); // the real frame's export + the latest redraw's
        }
        // A real frame releases the redraw copy too.
        pacer.submitFrame(decodedFrame(23));
        pacer.renderOnMainThread();
        assert(renderer.last == 23 && g_LiveExports <= 2);
        renderer.chainExports = false;
        SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
    }
    // Pacer teardown frees every frame it held, and their exports with them.
    assert(g_LiveExports == 0);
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
    std::cout << "Pacer newest-frame replacement, notification coalescing, arrival during render, idle redraw and paced capacity passed\n";
}
