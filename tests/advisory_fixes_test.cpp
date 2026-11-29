// Link with app objects except main.o and computermodel.o; compile with
// -fno-access-control, and run with Qt offscreen and SDL dummy video.
#include "../app/gui/computermodel.cpp"
#include "../app/streaming/video/ffmpeg.h"
#include <QGuiApplication>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTcpSocket>
#include <QElapsedTimer>
#include <QEventLoop>
#include <cassert>
#include <iostream>
QAtomicInt g_AsyncLoggingEnabled;

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    QTemporaryDir directory;
    assert(directory.isValid());
    qputenv("XDG_CACHE_HOME", directory.path().toUtf8());
    QCoreApplication::setOrganizationName("PortaTest");
    QCoreApplication::setApplicationName("AdvisoryFixes");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory.path());
    assert(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER | SDL_INIT_GAMECONTROLLER) == 0);

    NvComputer computer;
    computer.uuid = "test-host";
    computer.state = NvComputer::CS_ONLINE;
    computer.activeAddress = NvAddress("HOST.TAIL123.TS.NET.", 47989);
    assert(routeFor(&computer) == ComputerModel::RouteTailscale);
    for (auto address : {"100.64.0.1", "100.127.255.254", "fd7a:115c:a1e0::1", "host.tail.ts.net"}) {
        computer.activeAddress.setAddress(address);
        assert(routeFor(&computer) == ComputerModel::RouteTailscale);
        assert(addressText(computer.activeAddress).contains("Tailscale"));
    }
    for (auto address : {"192.168.1.2", "10.0.0.1", "172.16.0.1", "127.0.0.1", "::1"}) {
        computer.activeAddress.setAddress(address);
        assert(routeFor(&computer) == ComputerModel::RouteLan);
    }
    for (auto address : {"100.128.0.1", "8.8.8.8", "host.ts.net.example.org"}) {
        computer.activeAddress.setAddress(address);
        assert(routeFor(&computer) == ComputerModel::RouteInternet);
    }
    ComputerModel model;
    model.m_Computers.append(&computer);
    model.setWaking(computer.uuid, true);
    auto oldToken = model.m_WakeGeneration.value(computer.uuid);
    model.setWaking(computer.uuid, false);
    model.setWaking(computer.uuid, true);
    assert(model.m_WakeGeneration.value(computer.uuid) > oldToken);
    model.setWaking(computer.uuid, false);

    NvApp nvapp;
    Session session(&computer, nvapp);
    Session::s_ActiveSession = &session;
    for (int i = 0; i < 2; i++) {
        FFmpegVideoDecoder decoder(false);
        decoder.m_LatencyStats = &session.latencyStats();
        decoder.m_LatencyStats->received(100, 0, 0);
        decoder.reset();
        assert(session.latencyStats().summary("test", "test", 0, 0)["received_frames"].toInt() == i + 1);
    }
    assert(!QFile::exists(directory.path() + "/porta/last-session.log"));
    assert(session.latencyStats().save("test", "test", 0, 0));

    // Reapply the remembered interrupt after moonlight-common-c resets its flag.
    extern bool ConnectionInterrupted;
    session.m_InterruptRequested = true;
    ConnectionInterrupted = false;
    Session::clStageStarting(STAGE_PLATFORM_INIT);
    assert(ConnectionInterrupted);
    assert(!session.startConnectionAsync()); // Cancel before worker startup needs no input handler.
    session.m_InterruptRequested = false;

    // Initialize-only discard releases exactly this session's SDL video reference.
    assert(SDL_InitSubSystem(SDL_INIT_VIDEO) == 0);
    session.m_VideoInitialized = true;
    session.discard(); session.discard();
    assert(SDL_WasInit(SDL_INIT_VIDEO) != 0); // The test's original reference remains.

    // A local TCP peer deliberately never completes TLS. Cancel must abort the
    // pending launch request on the connection worker, rather than wait 120 s.
    QTcpServer peer;
    assert(peer.listen(QHostAddress::LocalHost, 0));
    computer.activeAddress = NvAddress("127.0.0.1", peer.serverPort());
    computer.activeHttpsPort = peer.serverPort();
    computer.currentGameId = 0;
    computer.isNvidiaServerSoftware = false;
    computer.serverCert = QSslCertificate();
    LiInitializeStreamConfiguration(&session.m_StreamConfig);
    session.m_InputHandler = new SdlInputHandler(*StreamingPreferences::get(), 1280, 720);
    QEventLoop loop;
    QElapsedTimer elapsed; elapsed.start();
    bool connected = true;
    QObject::connect(&peer, &QTcpServer::newConnection, &session, [&] {
        auto socket = peer.nextPendingConnection();
        socket->setParent(&peer);
        QTimer::singleShot(20, &session, &Session::interrupt);
    });
    auto worker = QThread::create([&] { connected = session.startConnectionAsync(); });
    QObject::connect(worker, &QThread::finished, &loop, &QEventLoop::quit);
    QTimer::singleShot(5000, &loop, [&] { std::cerr << "Cancellation timed out\n"; std::abort(); });
    worker->start(); loop.exec(); worker->wait(); delete worker;
    assert(!connected && session.m_InterruptRequested && elapsed.elapsed() < 2000);
    delete session.m_InputHandler; session.m_InputHandler = nullptr;
    Session::s_ActiveSession = nullptr;
    SDL_Quit();
    std::cout << "Route classification, wake tokens, decoder recreation, cancellation and initialized-only cleanup passed\n";
}
