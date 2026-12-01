// Link with app objects except main.o. All HTTP stays on a local fake peer.
#include "../app/backend/computermanager.h"
#include <QCoreApplication>
#include <QAtomicInt>
#include <QElapsedTimer>
#include <QHostInfo>
#include <QNetworkProxy>
#include <QSettings>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThreadPool>
#include <atomic>
#include <cassert>
#include <iostream>

QAtomicInt g_AsyncLoggingEnabled;
static std::atomic<int> numericLookups{0}, hostnameLookups{0};

// Interpose Qt's blocking resolver to catch calls made BEFORE HTTP. Numeric
// requests must never enter it; the hostname fixture must still use it.
QHostInfo QHostInfo::fromName(const QString& host)
{
    QHostInfo result;
    const QHostAddress address(host);
    if (!address.isNull()) {
        ++numericLookups;
        result.setAddresses({address});
    } else {
        ++hostnameLookups;
        result.setAddresses({QHostAddress::LocalHost});
    }
    return result;
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir directory;
    assert(directory.isValid());
    QCoreApplication::setOrganizationName("PortaTest");
    QCoreApplication::setApplicationName("HostResolution");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory.path());
    QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
    auto prefs = StreamingPreferences::get();
    prefs->detectNetworkBlocking = false;
    ComputerManager manager(prefs);
    QTcpServer server;
    assert(server.listen(QHostAddress::LocalHost));
    bool contacted = false, completed = false;
    QObject::connect(&server, &QTcpServer::newConnection, &app, [&] {
        contacted = true;
        auto socket = server.nextPendingConnection();
        socket->abort(); socket->deleteLater();
    });
    QObject::connect(&manager, &ComputerManager::manualAddResult, &app,
                     [&](QString, QString, int, bool, QString) { completed = true; });
    // Linux connects the unspecified destination to loopback. Unlike a loopback
    // literal, it isn't rejected by the explicit self-address guard, allowing the
    // real PendingAddTask to run without sending traffic outside this machine.
    manager.addNewHost(NvAddress("0.0.0.0", server.serverPort()), false);
    QElapsedTimer timer; timer.start();
    while (!completed && timer.elapsed() < 5000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(1);
    }
    assert(completed && contacted && numericLookups.load() == 0);
    completed = false;
    manager.addNewHost(NvAddress("fixture.invalid", server.serverPort()), false);
    timer.restart();
    while (!completed && timer.elapsed() < 5000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(1);
    }
    assert(completed && hostnameLookups.load() == 1 && numericLookups.load() == 0);
    QThreadPool::globalInstance()->waitForDone();
    std::cout << "Host-add numeric literals bypass blocking reverse DNS; hostnames still resolve\n";
}
