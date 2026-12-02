// Linked with real app objects by run_input_capture_wayland_test.py.
#include "../app/streaming/input/input.h"
#include "fake-input.h"
#include <QGuiApplication>
#include <QAtomicInt>
#include <QSettings>
#include <QTemporaryDir>
#include <wayland-client.h>
#include <cassert>
#include <cstring>
#include <iostream>

QAtomicInt g_AsyncLoggingEnabled;
static org_kde_kwin_fake_input* injector;
static unsigned sent = 0;
extern "C" {
int __wrap_LiSendMousePositionEvent(short, short, short, short) { ++sent; return 0; }
int __wrap_LiSendMouseMoveEvent(short, short) { ++sent; return 0; }
int __wrap_LiSendMouseButtonEvent(char, int) { return 0; }
int __wrap_LiSendHighResScrollEvent(short) { return 0; }
int __wrap_LiSendHighResHScrollEvent(short) { return 0; }
}
static void global(void*, wl_registry* registry, uint32_t name, const char* interface, uint32_t version) {
    if (!strcmp(interface, org_kde_kwin_fake_input_interface.name)) {
        assert(version >= 5);
        injector = static_cast<org_kde_kwin_fake_input*>(wl_registry_bind(
            registry, name, &org_kde_kwin_fake_input_interface, 5));
    }
}
static void removed(void*, wl_registry*, uint32_t) {}
int main(int argc, char** argv)
{
    assert(std::getenv("XDG_RUNTIME_DIR") &&
           std::strstr(std::getenv("XDG_RUNTIME_DIR"), "/porta-input-wayland-"));
    assert(!strcmp(std::getenv("WAYLAND_DISPLAY"), "porta-input-test"));
    QGuiApplication app(argc, argv);
    QTemporaryDir settings;
    QCoreApplication::setOrganizationName("PortaTest");
    QCoreApplication::setApplicationName("InputCaptureWayland");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    assert(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) == 0);
    auto* display = wl_display_connect(nullptr);
    assert(display);
    auto* registry = wl_display_get_registry(display);
    const wl_registry_listener listener = {global, removed};
    wl_registry_add_listener(registry, &listener, nullptr);
    assert(wl_display_roundtrip(display) >= 0 && injector);
    org_kde_kwin_fake_input_authenticate(injector, "Porta input regression", "Private compositor only");
    wl_display_roundtrip(display);
    auto* window = SDL_CreateWindow("Porta private input regression", 0, 0, 800, 600,
                                    SDL_WINDOW_FULLSCREEN_DESKTOP);
    assert(window);
    auto* renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    assert(renderer);
    SDL_RenderClear(renderer);
    SDL_RenderPresent(renderer);
    auto prefs = StreamingPreferences::get();
    prefs->absoluteMouseMode = true;
    {
        SdlInputHandler input(*prefs, 800, 600);
        input.setWindow(window);
        auto pump = [&](unsigned ms, bool raw) {
            const auto start = SDL_GetTicks();
            while (SDL_GetTicks() - start < ms) {
                SDL_Event event;
                while (SDL_PollEvent(&event)) {
                    if (event.type == SDL_WINDOWEVENT) input.notifyWindowEvent(event.window);
                    if (event.type == SDL_MOUSEMOTION) input.handleMouseMotionEvent(&event.motion);
                }
                if (raw) input.notifyTouchpadMotion(SDL_GetTicks(), 1);
                input.pollInputHealth();
                SDL_Delay(5);
            }
        };
        auto move = [&](int x, int y) {
            org_kde_kwin_fake_input_pointer_motion_absolute(injector, wl_fixed_from_int(x), wl_fixed_from_int(y));
            wl_display_roundtrip(display);
            pump(150, false);
        };
        pump(500, false);
        input.setCaptureActive(true);
        move(300, 250); move(400, 300);
        assert(input.isCaptureActive() && sent > 0);
        // Inject a stale backend constraint: a single-pixel region traps the
        // pointer. Raw motion is simulated; all compositor input stays private.
        SDL_Rect trapped = {400, 300, 1, 1};
        assert(SDL_SetWindowMouseRect(window, &trapped) == 0);
        pump(200, false);
        move(550, 450);
        int trappedX, trappedY;
        SDL_GetMouseState(&trappedX, &trappedY);
        assert(trappedX == 400 && trappedY == 300);
        const unsigned before = sent;
        pump(5600, true);
        assert(input.m_CaptureRecovery.stallRecovered);
        assert(!input.m_CaptureRecovery.backendResetPending && input.m_ConstraintRectEnabled);
        assert(sent > before); // Reconciliation synchronizes, but is not proof.
        assert(input.m_CaptureRecovery.stallRecovered);
        move(500, 350);
        assert(!input.m_CaptureRecovery.stallRecovered);
        int x, y; SDL_GetMouseState(&x, &y);
        assert(x == 500 && y == 350);
        std::cout << "PASS private KWin: real SDL confinement released/restored; SDL motion confirms recovery at "
                  << x << ',' << y << '\n';
        input.setCaptureActive(false);
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    org_kde_kwin_fake_input_destroy(injector);
    wl_registry_destroy(registry);
    wl_display_disconnect(display);
    SDL_Quit();
}
