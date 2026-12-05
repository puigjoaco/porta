#pragma once

#include "../../decoder.h"
#include "../../latencystats.h"
#include "../renderer.h"

#include <QQueue>
#include <QMutex>
#include <QWaitCondition>

// The maximum number of frames pacer will ever hold is:
// - 3 frames in the pacing queue
// - 1 frame removed from the render queue in the process of rendering
// - 1 frame for deferred free
#define PACER_MAX_OUTSTANDING_FRAMES (3 + 1 + 1)

// No video for this long means the stream is idle (a static-idle host sends
// nothing on an unchanged screen; otherwise repeats arrive at >= fps/2).
#define PACER_REDRAW_IDLE_US 100000

class IVsyncSource {
public:
    virtual ~IVsyncSource() {}
    virtual bool initialize(SDL_Window* window, int displayFps) = 0;

    // Asynchronous sources produce callbacks on their own, while synchronous
    // sources require calls to waitForVsync().
    virtual bool isAsync() = 0;

    virtual bool waitForVsync() {
        // Synchronous sources must implement waitForVsync()!
        SDL_assert(false);
        return false;
    }
};

// The Pacer sits between the overlay manager and the renderer so that overlay
// changes can still be shown while the host sends no video (static screen).
class Pacer : public Overlay::IOverlayRenderer
{
public:
    Pacer(IFFmpegRenderer* renderer, PVIDEO_STATS videoStats, SessionLatencyStats* latencyStats = nullptr);

    ~Pacer();

    void submitFrame(AVFrame* frame);

    bool initialize(SDL_Window* window, int maxVideoFps, bool enablePacing);

    void signalVsync();

    void renderOnMainThread();

    // Forwards to the renderer, then requests a redraw for an idle stream.
    void notifyOverlayUpdated(Overlay::OverlayType type) override;

    // Show overlay or window changes even if no new video frame arrives: once no
    // frame has been submitted for PACER_REDRAW_IDLE_US, the last frame is drawn
    // again. While video flows, the next real frame carries the change instead.
    void requestRedraw();

private:
    static int vsyncThread(void* context);

    static int renderThread(void* context);

    void handleVsync(int timeUntilNextVsyncMillis);

    void enqueueFrameForRenderingAndUnlock(AVFrame* frame);

    void renderFrame(AVFrame* frame, bool redraw = false);

    // Queue lock held. Returns 0 when a pending redraw should run now, the
    // milliseconds left until the stream counts as idle, or -1 if none is pending.
    int redrawWaitMsLocked();

    // Rendering thread only: a new reference to the last rendered frame.
    AVFrame* lastFrameForRedraw();

    // Called with the queue lock held; caller frees the returned frame after unlocking.
    AVFrame* dropFrameForEnqueue(QQueue<AVFrame*>& queue);

    QQueue<AVFrame*> m_RenderQueue;
    QQueue<AVFrame*> m_PacingQueue;
    QQueue<int> m_PacingQueueHistory;
    QQueue<int> m_RenderQueueHistory;
    QMutex m_FrameQueueLock;
    QWaitCondition m_RenderQueueNotEmpty;
    QWaitCondition m_PacingQueueNotEmpty;
    QWaitCondition m_VsyncSignalled;
    SDL_Thread* m_RenderThread;
    SDL_Thread* m_VsyncThread;
    AVFrame* m_DeferredFreeFrame;
    bool m_Stopping;
    bool m_VsyncPending;

    IVsyncSource* m_VsyncSource;
    IFFmpegRenderer* m_VsyncRenderer;
    int m_MaxVideoFps;
    int m_DisplayFps;
    PVIDEO_STATS m_VideoStats;
    SessionLatencyStats* m_LatencyStats;
    int m_RendererAttributes;
    bool m_RedrawRequested = false;
    AVFrame* m_DeferredRedrawFrame = nullptr;  // last redraw copy, freed at the next render
    uint64_t m_LastSubmitUs = 0;
};
