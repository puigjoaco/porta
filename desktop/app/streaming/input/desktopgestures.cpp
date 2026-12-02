#include "desktopgestures.h"
#include "swiperecognizer.h"
#include "touchpadmotion.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusReply>
#include <QDebug>
#include <QDir>
#include <QTemporaryFile>

#include "SDL_compat.h"

#include <linux/input.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vector>

DesktopGestures::~DesktopGestures()
{
    requestInterruption();
    wait();
}

namespace {
bool hasBit(const unsigned long* bits, int bit)
{
    constexpr int wordBits = sizeof(unsigned long) * 8;
    return bits[bit / wordBits] & (1UL << (bit % wordBits));
}

bool toggleWindow(bool minimize, QDBusInterface& scripting, const QString& scriptName)
{
    // KWin owns activation on Wayland. Match only this process's streaming
    // window, never the hidden Qt home window or another Porta instance.
    QTemporaryFile script(QDir::tempPath() + "/porta-gesture-XXXXXX.js");
    if (!script.open()) return false;
    const auto text = QStringLiteral(
        "workspace.windowList().forEach(function(w) {"
        "if (!w.normalWindow || w.pid !== %1 || "
        "String(w.resourceClass) !== 'app.porta' || !/ - Porta$/.test(w.caption)) return;"
        "w.minimized = %2;"
        "if (!%2) { w.fullScreen = true; workspace.activeWindow = w; }"
        "});")
        .arg(QCoreApplication::applicationPid()).arg(minimize ? "true" : "false").toUtf8();
    if (script.write(text) != text.size() || !script.flush()) return false;
    const QDBusReply<int> loaded = scripting.call("loadScript", script.fileName(), scriptName);
    if (!loaded.isValid() || loaded.value() < 0) return false;
    QDBusInterface instance("org.kde.KWin", QString("/Scripting/Script%1").arg(loaded.value()),
                            "org.kde.kwin.Script", QDBusConnection::sessionBus());
    instance.setTimeout(2000);
    const QDBusMessage result = instance.call("run");
    const QDBusReply<bool> unloaded = scripting.call("unloadScript", scriptName);
    return result.type() != QDBusMessage::ErrorMessage && unloaded.isValid() && unloaded.value();
}
}

void DesktopGestures::run()
{
    QDBusInterface scripting("org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting",
                             QDBusConnection::sessionBus());
    scripting.setTimeout(2000);
    if (!scripting.isValid()) {
        qInfo() << "Porta touchpad gestures require KWin scripting";
        return;
    }

    struct Device { pollfd poll; ThreeFingerSwipe swipe; bool dropped = false; TouchpadMotion motion; uint32_t contactStart = 0; };
    std::vector<Device> devices;
    for (const QString& name : QDir("/dev/input").entryList({"event*"}, QDir::System | QDir::Files)) {
        const int fd = open(("/dev/input/" + name).toLocal8Bit().constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        unsigned long keys[(KEY_MAX + 8 * sizeof(unsigned long)) / (8 * sizeof(unsigned long))] = {};
        input_absinfo x{}, y{};
        if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) >= 0 &&
            hasBit(keys, BTN_TOOL_FINGER) && hasBit(keys, BTN_TOOL_TRIPLETAP) &&
            ioctl(fd, EVIOCGABS(ABS_X), &x) >= 0 && ioctl(fd, EVIOCGABS(ABS_Y), &y) >= 0 &&
            x.maximum > x.minimum && y.maximum > y.minimum) {
            // Read without EVIOCGRAB: the compositor keeps receiving all input.
            devices.push_back({{fd, POLLIN, 0}, ThreeFingerSwipe(x.maximum - x.minimum, y.maximum - y.minimum), false, {}, 0});
        } else {
            close(fd);
        }
    }
    if (devices.empty()) {
        qInfo() << "No readable three-finger touchpad found for Porta gestures";
        return;
    }
    m_Available = true;
    const QString scriptName = QString("porta-gestures-%1").arg(QCoreApplication::applicationPid());
    std::vector<pollfd> descriptors;
    for (const auto& device : devices) descriptors.push_back(device.poll);
    while (!isInterruptionRequested()) {
        const int ready = poll(descriptors.data(), descriptors.size(), 100);
        if (ready < 0 && errno != EINTR) break;
        if (ready <= 0) continue;
        for (size_t i = 0; i < devices.size() && !isInterruptionRequested(); ++i) {
            auto& device = devices[i];
            if (descriptors[i].revents & (POLLHUP | POLLERR | POLLNVAL)) {
                close(descriptors[i].fd);
                descriptors[i].fd = -1;
                continue;
            }
            if (!(descriptors[i].revents & POLLIN)) continue;
            input_event event;
            while (!isInterruptionRequested() && read(descriptors[i].fd, &event, sizeof(event)) == sizeof(event)) {
                if (event.type == EV_KEY && event.code == BTN_TOUCH && event.value)
                    device.contactStart = SDL_GetTicks();
                if (device.motion.event(event.type, event.code, event.value)) {
                    m_PointerActivity.store((uint64_t(SDL_GetTicks()) << 32) | device.contactStart,
                                            std::memory_order_relaxed);
                }
                if (event.type == EV_SYN && event.code == SYN_DROPPED) {
                    device.swipe.reset();
                    device.dropped = true;
                } else if (device.dropped) {
                    // Discard the damaged contact until all three fingers lift.
                    if (event.type == EV_KEY && event.code == BTN_TOOL_TRIPLETAP && event.value == 0)
                        device.dropped = false;
                } else if (event.type == EV_KEY && event.code == BTN_TOOL_TRIPLETAP) {
                    device.swipe.fingers(event.value == 1);
                } else if (event.type == EV_ABS && event.code == ABS_X) {
                    device.swipe.x(event.value);
                } else if (event.type == EV_ABS && event.code == ABS_Y) {
                    device.swipe.y(event.value);
                } else if (event.type == EV_SYN && event.code == SYN_REPORT) {
                    const auto action = device.swipe.sync();
                    if (action != ThreeFingerSwipe::Action::None) {
                        const bool minimize = action == ThreeFingerSwipe::Action::Minimize;
                        if (toggleWindow(minimize, scripting, scriptName) && !isInterruptionRequested()) {
                            // Let the session hide its gesture hint and note the round trip.
                            SDL_Event applied = {};
                            applied.type = SDL_USEREVENT;
                            applied.user.code = kGestureAppliedEventCode;
                            applied.user.data1 = (void*)(uintptr_t)(minimize ? 1 : 0);
                            SDL_PushEvent(&applied);
                        }
                        else {
                            qWarning() << "KWin could not apply the Porta touchpad gesture";
                        }
                    }
                }
            }
        }
    }
    // Unload only our own script, also after a timeout from KWin.
    scripting.call("unloadScript", scriptName);
    for (const auto& descriptor : descriptors) if (descriptor.fd >= 0) close(descriptor.fd);
}
