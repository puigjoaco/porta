#include "cameraportal.h"
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusUnixFileDescriptor>
#include <QEventLoop>
#include <QTimer>
#include <QUuid>
#include <unistd.h>
#include <SDL.h>
#include <fcntl.h>

CameraPortal::~CameraPortal()
{
    if (!m_ConnectionName.isEmpty()) QDBusConnection::disconnectFromBus(m_ConnectionName);
}

void CameraPortal::response(uint code, const QVariantMap&)
{
    m_Response = code;
    m_Responded = true;
}

int CameraPortal::open(const std::atomic<bool>& stopping)
{
    if (stopping.load()) return -1;
    // A private connection gives each attempt an independent request namespace
    // and closes pending portal work when the attempt ends.
    m_ConnectionName = "porta-camera-" + QUuid::createUuid().toString(QUuid::Id128);
    int fd = -1;
    const char* failure = "session bus connection failed";
    {
        auto bus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, m_ConnectionName);
        if (bus.isConnected()) {
            failure = "portal response subscription failed";
            QString sender = bus.baseService().mid(1);
            sender.replace('.', '_');
            const QString token = "camera_" + QUuid::createUuid().toString(QUuid::Id128);
            QString requestPath = "/org/freedesktop/portal/desktop/request/" + sender + "/" + token;
            const QString service = "org.freedesktop.portal.Desktop";
            const QString cameraInterface = "org.freedesktop.portal.Camera";
            const QString requestInterface = "org.freedesktop.portal.Request";
            // Subscribe before AccessCamera: a cached permission may respond
            // before the method reply arrives.
            if (bus.connect(service, requestPath, requestInterface, "Response", this,
                            SLOT(response(uint,QVariantMap)))) {
                QEventLoop loop;
                QTimer poll, deadline;
                bool timedOut = false;
                deadline.setSingleShot(true);
                connect(&deadline, &QTimer::timeout, &loop, [&] { timedOut = true; loop.quit(); });
                connect(&poll, &QTimer::timeout, &loop, [&] {
                    if (stopping.load() || m_Responded) loop.quit();
                });
                auto access = QDBusMessage::createMethodCall(service, "/org/freedesktop/portal/desktop",
                                                            cameraInterface, "AccessCamera");
                access << QVariantMap{{"handle_token", token}};
                QDBusPendingCallWatcher watcher(bus.asyncCall(access, 120000));
                bool accessFailed = false;
                connect(&watcher, &QDBusPendingCallWatcher::finished, &loop, [&] {
                    QDBusPendingReply<QDBusObjectPath> reply = watcher;
                    accessFailed = reply.isError() || reply.value().path() != requestPath;
                    if (accessFailed) loop.quit();
                });
                poll.start(25);
                deadline.start(120000);
                loop.exec();
                poll.stop(); deadline.stop();
                failure = timedOut ? "portal permission request timed out" : accessFailed ? "portal permission request failed" :
                          m_Response == 1 ? "portal permission was denied or dismissed" : "portal permission request was cancelled or failed";
                if (!stopping.load() && !timedOut && !accessFailed && m_Responded && m_Response == 0) {
                    failure = "portal PipeWire remote could not be opened";
                    auto remote = QDBusMessage::createMethodCall(service, "/org/freedesktop/portal/desktop",
                                                                cameraInterface, "OpenPipeWireRemote");
                    remote << QVariantMap{};
                    QDBusPendingCallWatcher remoteWatcher(bus.asyncCall(remote, 10000));
                    connect(&remoteWatcher, &QDBusPendingCallWatcher::finished, &loop, &QEventLoop::quit);
                    // Reset the permission-response check while waiting for the FD.
                    m_Responded = false;
                    poll.start(25);
                    deadline.start(10000);
                    if (!remoteWatcher.isFinished()) loop.exec();
                    poll.stop(); deadline.stop();
                    if (!stopping.load() && !timedOut && remoteWatcher.isFinished()) {
                        QDBusPendingReply<QDBusUnixFileDescriptor> reply = remoteWatcher;
                        if (!reply.isError() && reply.value().isValid()) {
                            fd = fcntl(reply.value().fileDescriptor(), F_DUPFD_CLOEXEC, 0);
                            if (fd < 0) failure = "portal PipeWire descriptor duplication failed";
                        }
                    }
                }
                if (timedOut) failure = "portal request timed out";
                if (stopping.load() || timedOut || accessFailed) {
                    auto close = QDBusMessage::createMethodCall(service, requestPath, requestInterface, "Close");
                    bus.asyncCall(close);
                }
            }
        }
    }
    if (fd < 0 && !stopping.load()) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Camera unavailable: %s; continuing stream", failure);
    }
    return fd;
}
