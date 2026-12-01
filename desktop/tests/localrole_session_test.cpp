// Link with app objects except main.o; compile with -fno-access-control.
// Offscreen only: no stream, real input device or host service is started.
#include "../app/streaming/session.h"
#include "../app/streaming/input/desktopgestures.h"
#include "../app/backend/computermanager.h"
#include <QGuiApplication>
#include <QAtomicInt>
#include <QElapsedTimer>
#include <QFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QTimer>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#include <cassert>
#include <iostream>

QAtomicInt g_AsyncLoggingEnabled;

class SlowGestures : public DesktopGestures {
    void run() override { QThread::msleep(350); }
};

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    QTemporaryDir directory;
    assert(directory.isValid());
    qputenv("XDG_RUNTIME_DIR", directory.path().toUtf8());
    qputenv("PATH", directory.path().toUtf8());
    QCoreApplication::setOrganizationName("PortaTest");
    QCoreApplication::setApplicationName("LocalRoleSession");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory.path());
    QFile command(directory.path() + "/porta-hostctl");
    assert(command.open(QIODevice::WriteOnly));
    command.write("#!/bin/sh\n/bin/sleep 0.35\necho called > \"$0.called\"\necho '{\"busy\":true}'\n");
    command.close();
    assert(command.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    auto until = [&](auto condition) {
        QElapsedTimer deadline; deadline.start();
        while (!condition() && deadline.elapsed() < 5000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            QThread::msleep(1);
        }
        assert(condition());
    };
    const int incoming = ::open((directory.path() + "/porta-incoming.lock").toLocal8Bit(),
                                O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    assert(incoming >= 0 && ::flock(incoming, LOCK_EX | LOCK_NB) == 0);
    NvApp remoteApp;
    {
        Session session(nullptr, remoteApp);
        QString error;
        QObject::connect(&session, &Session::displayLaunchError, &app, [&](const QString& message) { error = message; });
        // Incoming refusal must precede stream, SDL and null-computer access.
        assert(!session.initialize(nullptr));
        assert(error.contains("being controlled") && !OutgoingRoleLease::active());
        bool finished = false;
        int ticks = 0;
        QTimer heartbeat;
        QObject::connect(&heartbeat, &QTimer::timeout, &app, [&] { ++ticks; });
        heartbeat.start(0);
        QObject::connect(&session, &Session::initializationFinished, &app, [&](bool success) {
            assert(!success); finished = true;
        });
        QElapsedTimer elapsed; elapsed.start();
        session.initializeAsync(nullptr);
        assert(!finished && elapsed.elapsed() < 100);
        until([&] { return finished; });
        assert(ticks > 0 && !OutgoingRoleLease::active());
        assert(!QFile::exists(directory.path() + "/porta-hostctl.called")); // No status subprocess.
    }
    assert(::flock(incoming, LOCK_UN) == 0);
    ::close(incoming);
    {
        Session cancelled(nullptr, remoteApp);
        bool finished = false;
        QObject::connect(&cancelled, &Session::initializationFinished, &app, [&](bool success) {
            assert(!success); finished = true;
        });
        cancelled.initializeAsync(nullptr);
        cancelled.interrupt(); // Before any admission completion is delivered.
        until([&] { return finished; });
        assert(!cancelled.m_OutgoingRole && !cancelled.m_VideoInitialized && !OutgoingRoleLease::active());
    }
    {
        // Destroying the context disconnects the continuation and lets its plain
        // worker state release the lease without accessing the deleted Session.
        auto destroyed = new Session(nullptr, remoteApp);
        destroyed->initializeAsync(nullptr);
        delete destroyed;
        QElapsedTimer elapsed; elapsed.start();
        until([&] { return elapsed.elapsed() > 100 && !OutgoingRoleLease::active(); });
    }
    {
        // An unavailable KWin may keep the gesture worker occupied. Dispatching
        // deferred disconnect cleanup must still return and keep GUI timers alive.
        QSettings settings;
        NvComputer computer(settings);
        Session session(&computer, remoteApp);
        session.m_DesktopGestures = std::make_unique<SlowGestures>();
        session.m_DesktopGestures->start();
        until([&] { return session.m_DesktopGestures->isRunning(); });
        assert(Session::s_ActiveSessionSemaphore.tryAcquire());
        Session::s_ActiveSession = &session;
        session.m_AsyncConnectionSuccess = false;
        session.m_UnexpectedTermination = true;
        bool deleted = false;
        QObject::connect(&session, &Session::readyForDeletion, &app, [&] { deleted = true; });
        QElapsedTimer elapsed; elapsed.start();
        session.exec();
        assert(elapsed.elapsed() < 100);
        int ticks = 0;
        QTimer heartbeat;
        QObject::connect(&heartbeat, &QTimer::timeout, &app, [&] { ++ticks; });
        heartbeat.start(5);
        until([&] { return deleted; });
        assert(ticks > 10 && !session.m_DesktopGestures->isRunning());
        QThreadPool::globalInstance()->waitForDone();
    }
    {
        // An unrelated host's advertised/saved LAN address may match this client;
        // only its contacted active endpoint can establish local identity.
        ComputerManager manager(StreamingPreferences::get());
        QSettings settings;
        auto remote = new NvComputer(settings);
        remote->uuid = "wan-peer"; remote->name = "WAN peer";
        remote->localAddress = NvAddress("127.0.0.1", 47989);
        remote->manualAddress = NvAddress("127.0.0.2", 47989);
        remote->activeAddress = NvAddress("198.51.100.10", 47989);
        manager.m_KnownHosts.insert(remote->uuid, remote);
        assert(manager.getComputers().contains(remote));
        remote->activeAddress = NvAddress(); // Saved addresses alone prove nothing.
        assert(manager.getComputers().contains(remote));
        remote->activeAddress = NvAddress("127.0.0.1", 47989);
        assert(!manager.getComputers().contains(remote));
    }
    std::cout << "Role admission, async cancellation/destruction, deferred gesture joining and contacted-endpoint identity passed\n";
}
