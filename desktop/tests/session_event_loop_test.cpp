// Link with the app objects except main.o. Exercise the real Session::exec()
// without a host, packets, hardware input, or a decoder/renderer dependency.
#include "../app/streaming/session.h"
#include "../app/backend/nvcomputer.h"
#include <QAtomicInt>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QThreadPool>
#include <QTimer>
#include <atomic>
#include <cassert>
#include <chrono>
#include <iostream>
#include <thread>

QAtomicInt g_AsyncLoggingEnabled;

class Decoder : public IVideoDecoder {
public:
    bool initialize(PDECODER_PARAMETERS) override { return true; }
    bool isHardwareAccelerated() override { return false; }
    bool isAlwaysFullScreen() override { return false; }
    bool isHdrSupported() override { return false; }
    int getDecoderCapabilities() override { return 0; }
    int getDecoderColorspace() override { return COLORSPACE_REC_709; }
    int getDecoderColorRange() override { return COLOR_RANGE_LIMITED; }
    QSize getDecoderMaxResolution() override { return {}; }
    int submitDecodeUnit(PDECODE_UNIT) override { return DR_OK; }
    void renderFrameOnMainThread() override { ++frames; }
    void setHdrMode(bool) override {}
    bool notifyWindowChanged(PWINDOW_STATE_CHANGE_INFO) override { return true; }
    static int frames;
};
int Decoder::frames = 0;

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    app.setOrganizationName("PortaEventLoopTest");
    app.setApplicationName("PortaEventLoopTest");
    assert(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) == 0);
    QQuickWindow window;
    QQmlEngine qml;
    QQmlComponent scene(&qml);
    scene.setData("import QtQuick; Rectangle { width: 640; height: 480; color: 'navy' }", QUrl());
    std::unique_ptr<QQuickItem> item(qobject_cast<QQuickItem*>(scene.create()));
    assert(item);
    item->setParentItem(window.contentItem());
    window.setTitle("Porta event loop test");
    window.resize(640, 480);
    window.show();
    QCoreApplication::processEvents();

    StreamingPreferences prefs(nullptr);
    prefs.windowMode = StreamingPreferences::WM_WINDOWED;
    prefs.keepAwake = prefs.desktopGestures = prefs.quitAppAfter = false;
    prefs.microphone = prefs.camera = false;
    prefs.showPerformanceOverlay = false;
    prefs.gestureHintShownCount = 100;
    NvComputer computer;
    computer.name = "Event loop fixture";
    computer.uuid = "event-loop-fixture";
    NvApp nvapp;
    Session session(&computer, nvapp, &prefs);
    Session::s_ActiveSessionSemaphore.acquire();
    Session::s_ActiveSession = &session;
    session.m_QtWindow = &window;
    session.m_IsFullScreen = false;
    session.m_AsyncConnectionSuccess = true;
    LiInitializeStreamConfiguration(&session.m_StreamConfig);
    session.m_StreamConfig.width = 640;
    session.m_StreamConfig.height = 480;
    session.m_StreamConfig.fps = 60;
    session.m_InputHandler = new SdlInputHandler(prefs, 640, 480);
    session.m_VideoDecoder = new Decoder;

    int heartbeats = 0;
    bool hiddenAtHandover = false;
    bool interrupted = false;
    bool deferredDeleted = false;
    auto* deferred = new QObject(&session);
    QObject::connect(deferred, &QObject::destroyed, [&] { deferredDeleted = true; });
    QTimer::singleShot(150, &session, [deferred] { deferred->deleteLater(); });
    const QString mode = argc > 1 ? QString::fromLocal8Bit(argv[1]) : "idle";
    QTimer heartbeat;
    heartbeat.setInterval(20);
    QObject::connect(&heartbeat, &QTimer::timeout, [&] { ++heartbeats; });
    heartbeat.start();
    if (mode == "native-close") {
        // The private KWin sends xdg_toplevel.close to Qt while SDL owns the
        // thread. This must reach Qt, even though SDL has a different wl_display.
        QObject::connect(&window, &QQuickWindow::closing, &session, [&] {
            interrupted = true;
            hiddenAtHandover = true;
            session.interrupt();
        });
        std::cout << "READY native-close" << std::endl;
    }
    else {
        QTimer::singleShot(150, &session, [&] {
            // Model the QML transition finishing after SDL has taken the thread.
            window.hide();
        });
        QTimer::singleShot(250, &session, [&] {
            hiddenAtHandover = !window.isVisible();
        });
        QTimer::singleShot(350, &session, [&] {
            interrupted = true;
            session.interrupt();
        });
    }

    const bool busy = mode == "busy";
    std::atomic_bool done{false};
    std::thread producer([&] {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (!done && std::chrono::steady_clock::now() < deadline) {
            if (busy) {
                SDL_Event frame = {};
                frame.type = SDL_USEREVENT;
                frame.user.code = SDL_CODE_FRAME_READY;
                SDL_PushEvent(&frame);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (!done) {
            // Bound the old broken loop too, so regression failures clean up.
            SDL_Event quit = {};
            quit.type = SDL_QUIT;
            SDL_PushEvent(&quit);
        }
    });
    QElapsedTimer elapsed;
    elapsed.start();
    // Match production: Session::exec is entered from a Qt timer callback.
    QTimer::singleShot(0, &session, [&] {
        session.exec();
        app.quit();
    });
    app.exec();
    const auto duration = elapsed.elapsed();
    done = true;
    producer.join();
    QThreadPool::globalInstance()->waitForDone();
    SDL_Quit();
    assert(interrupted && "Qt interrupt timer starved inside Session::exec");
    assert(hiddenAtHandover && "Qt window was left above the stream");
    assert(deferredDeleted && "Qt deferred cleanup starved inside Session::exec");
    assert(heartbeats >= 2 && duration < 1000);
    assert(!busy || Decoder::frames > 100);
    std::cout << "Session Qt heartbeat, handover, " << mode.toStdString()
              << " SDL queue and interrupt: passed (" << duration << " ms)\n";
}
