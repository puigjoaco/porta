#include "../app/backend/phonebackend.h"
#include "../app/backend/phonemanager.h"
#include "../app/backend/localroleguard.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QSettings>
#include <QTemporaryDir>
#include <QElapsedTimer>
#include <QThread>
#include <QTimer>
#include <cassert>
#include <iostream>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

static void executable(const QString& path, const QByteArray& content = "#!/bin/sh\nexit 0\n")
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    assert(file.open(QIODevice::WriteOnly));
    assert(file.write(content) == content.size());
    file.close();
    assert(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
}

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    QTemporaryDir temporary;
    assert(temporary.isValid());
    qputenv("XDG_RUNTIME_DIR", temporary.path().toUtf8());
    QCoreApplication::setOrganizationName("PortaTest");
    QCoreApplication::setApplicationName("PhoneBackend");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temporary.path());

    const auto devices = PhoneBackend::parseDevices(
        "* daemon started successfully *\nList of devices attached\r\n"
        "FAKEUSB device usb:1-2 product:example model:Pixel_9_Pro device:example transport_id:1\n"
        "adb-FAKE-TLS._adb-tls-connect._tcp device model:Example_Phone transport_id:2\n"
        "192.0.2.10:12345 device model:Tablet__Plus_(2026) transport_id:3\n"
        "FAKEUNAUTH unauthorized usb:1-3 transport_id:4\nFAKEOFFLINE offline transport_id:5\n"
        "[2001:db8::1]:12345 device model:Phone_é_日本\n"
        "emulator-9998 device model:Virtual_Phone\n"
        "FAKEEMPTY device model: transport_id:8\n"
        "malformed\nignored recovery model:Recovery\n");
    assert(devices.size() == 8);
    assert(devices[0].serial == "FAKEUSB" && devices[0].model == "Pixel 9 Pro" && devices[0].transport == "usb");
    assert(devices[1].transport == "wireless");
    assert(devices[2].transport == "wireless" && devices[2].model == "Tablet  Plus (2026)");
    assert(devices[3].state == "unauthorized" && devices[3].model == "Android device");
    assert(devices[4].state == "offline");
    assert(devices[5].transport == "wireless" && devices[5].model == "Phone é 日本");
    assert(devices[6].transport == "emulator" && devices[7].model == "Android device");
    assert(PhoneBackend::devicesJson(devices)[0].toObject().value("available").toBool());
    assert(!PhoneBackend::devicesJson(devices)[3].toObject().value("available").toBool());

    const auto home = temporary.path() + "/home";
    const auto sdk = home + "/Android/Sdk/platform-tools/adb";
    const auto bin = temporary.path() + "/bin tools";
    const auto pathAdb = bin + "/adb";
    executable(sdk); executable(pathAdb);
    QString error;
    QProcessEnvironment environment;
    assert(PhoneBackend::resolveAdb({}, environment, home, &error) == sdk && error.isEmpty());
    environment.insert("PATH", bin);
    assert(PhoneBackend::resolveAdb({}, environment, home, &error) == pathAdb);
    assert(PhoneBackend::resolveAdb(sdk, environment, home, &error) == sdk);
    assert(PhoneBackend::resolveAdb("~/Android/Sdk/platform-tools/adb", environment, home, &error) == sdk);
    environment.insert("PORTA_ADB", pathAdb);
    assert(PhoneBackend::resolveAdb(sdk, environment, home, &error) == pathAdb);
    environment.insert("PORTA_ADB", temporary.path() + "/missing");
    assert(PhoneBackend::resolveAdb(sdk, environment, home, &error).isEmpty() && !error.isEmpty());
    environment.remove("PORTA_ADB"); environment.insert("ADB", sdk);
    assert(PhoneBackend::resolveAdb({}, environment, home, &error) == sdk);
    environment.remove("ADB");
    assert(PhoneBackend::resolveAdb(temporary.path() + "/missing", environment, home, &error).isEmpty());
    assert(PhoneBackend::resolveAdb({}, QProcessEnvironment(), temporary.path() + "/no-sdk", &error).isEmpty());
    assert(devices[5].transport == "wireless" && devices[5].model == QString::fromUtf8("Phone é 日本"));
    assert(devices[6].transport == "emulator" && devices[7].model == "Android device");
    assert(PhoneBackend::parseDevices("List of devices attached\n\n").isEmpty());
    assert(PhoneBackend::devicesJson(devices).size() == 8);

    QFile nonExecutable(bin + "/not-executable");
    assert(nonExecutable.open(QIODevice::WriteOnly)); nonExecutable.close();
    assert(PhoneBackend::resolveAdb(nonExecutable.fileName(), environment, home, &error).isEmpty());
    environment.insert("ADB_SERVER_SOCKET", "tcp:192.0.2.20:5037");
    assert(!PhoneBackend::checkAdbServer(sdk, environment, &error) && error.contains("endpoints"));
    environment.remove("ADB_SERVER_SOCKET");
    environment.insert("ANDROID_ADB_SERVER_ADDRESS", "192.0.2.20");
    assert(!PhoneBackend::checkAdbServer(sdk, environment, &error));
    assert(PhoneBackend::compatibleAdbProtocol("Android Debug Bridge version 1.0.41\nVersion 36.0.0\n", "OKAY00040029", &error));
    assert(!PhoneBackend::compatibleAdbProtocol("Android Debug Bridge version 1.0.40", "OKAY00040029", &error));
    assert(error.contains("different protocol"));
    assert(!PhoneBackend::compatibleAdbProtocol("unknown", "OKAY00040029", &error));
    assert(!PhoneBackend::compatibleAdbProtocol("Android Debug Bridge version 1.0.41", "FAIL0004oops", &error));
    assert(!PhoneBackend::compatibleAdbProtocol("Android Debug Bridge version 1.0.41", "OKAY0004", &error));

    const QList<QHostAddress> local = {QHostAddress("192.0.2.1"), QHostAddress("2001:db8::1"), QHostAddress("fe80::1%eth0")};
    assert(isLocalComputer({"192.0.2.1"}, local));
    assert(isLocalComputer({"::ffff:192.0.2.1"}, local));
    assert(isLocalComputer({"127.0.0.2"}, local));
    assert(isLocalComputer({"::1"}, local));
    assert(isLocalComputer({"LOCALHOST."}, local));
    assert(isLocalComputer({"2001:db8::1"}, local));
    assert(isLocalComputer({"fe80::1%eth0"}, local));
    assert(!isLocalComputer({"fe80::1%eth1"}, local));
    assert(!isLocalComputer({"fe80::1"}, local));
    assert(!isLocalComputer({"192.0.2.2", "desktop.local", "desktop", "0.0.0.0", "::"}, local));
    assert(!isLocalComputer({"192.0.2.1"}, {}));

    const PhoneBackend::Device hostile{"FAKE;echo danger", "Phone's name $(id)", "device", "usb"};
    const auto arguments = PhoneBackend::scrcpyArguments(hostile);
    assert(arguments.contains("--serial=" + hostile.serial));
    assert(arguments.contains("--window-title=Porta — " + hostile.model));
    for (const auto& option : {"--video-codec=h264", "--max-size=1280", "--video-bit-rate=8M", "--max-fps=60", "--video-buffer=0", "--no-audio", "--no-mipmaps", "--no-power-on", "--keyboard=sdk", "--mouse=sdk"}) assert(arguments.contains(option));
    assert(!arguments.contains("--kill-adb-on-close") && !arguments.contains("--turn-screen-off") && !arguments.contains("--stay-awake"));
    assert(PhoneBackend::commandLine("/fake/scrcpy", arguments, "/fake/sdk/adb").contains("Phone'\\''s name $(id)"));

    qputenv("PATH", bin.toUtf8());
    executable(bin + "/porta-hostctl", "#!/bin/sh\nprintf '%s\\n' '{\"busy\":false,\"active\":true}'\n");
    assert(!LocalRoleGuard::hostBusy(LocalRoleGuard::hostStatus()));
    assert(!LocalRoleGuard::hostBusy({{"enabled", true}, {"active", true}}));
    assert(LocalRoleGuard::hostBusy({{"busy", true}}));
    assert(LocalRoleGuard::hostBusy({{"streaming", true}}));
    assert(LocalRoleGuard::hostBusy({{"current_client", "fixture"}}));
    assert(!LocalRoleGuard::hostBusy({{"current_client", QJsonValue::Null}}));
    auto lease = OutgoingRoleLease::acquire(&error);
    assert(lease && error.isEmpty() && OutgoingRoleLease::active());
    assert(!OutgoingRoleLease::acquire(&error) && !error.isEmpty());
    assert(LocalRoleGuard().query().value("outgoing_active").toBool());
    lease.reset();
    assert(!OutgoingRoleLease::active());
    executable(bin + "/porta-hostctl", "#!/bin/sh\nprintf '%s\\n' '{\"busy\":true}'\n");
    const int incoming = ::open((temporary.path() + "/porta-incoming.lock").toLocal8Bit(), O_RDWR | O_CLOEXEC);
    assert(incoming >= 0 && ::flock(incoming, LOCK_EX | LOCK_NB) == 0);
    assert(!OutgoingRoleLease::acquire(&error) && error.contains("being controlled"));
    assert(::flock(incoming, LOCK_UN) == 0);
    ::close(incoming);
    assert(!OutgoingRoleLease::active());
    executable(bin + "/porta-hostctl", "#!/bin/sh\nprintf '%s\\n' 'invalid json'\n");
    lease = OutgoingRoleLease::acquire(&error);
    assert(lease); lease.reset();
    PhoneManager manager;
    manager.setAdbPath(sdk);
    assert(manager.adbPath() == sdk);
    assert(manager.rowCount() == 0 && manager.roleNames().value(PhoneManager::SerialRole) == "serial");
    assert(!manager.open("MISSING") && !manager.lastError().isEmpty());
    executable(sdk, "#!/bin/sh\nif [ \"$1\" = version ]; then /bin/sleep 0.15; echo 'Android Debug Bridge version 1.0.41'; else echo 'FAKE device usb:1 model:Test_Phone'; fi\n");
    executable(bin + "/porta-hostctl", "#!/bin/sh\n/bin/sleep 0.2\necho '{\"busy\":false}'\n");
    executable(bin + "/scrcpy", "#!/usr/bin/python3\nimport signal,time\nsignal.signal(signal.SIGTERM,signal.SIG_IGN)\ntime.sleep(30)\n");
    auto waitUntil = [](auto condition, int timeout=6000) {
        QElapsedTimer timer;timer.start();
        while(!condition() && timer.elapsed()<timeout){QCoreApplication::processEvents();QThread::msleep(2);}
        assert(condition());
    };
    manager.refresh();waitUntil([&]{return manager.rowCount()==1;});
    bool opened=false,closed=false;int heartbeats=0;
    QObject::connect(&manager,&PhoneManager::openFinished,&manager,[&](const QString& serial,bool success){assert(serial=="FAKE");opened=success;});
    QObject::connect(&manager,&PhoneManager::closeFinished,&manager,[&]{closed=true;});
    QTimer heartbeat;heartbeat.setInterval(10);QObject::connect(&heartbeat,&QTimer::timeout,&manager,[&]{++heartbeats;});heartbeat.start();
    QElapsedTimer responsiveness;responsiveness.start();
    assert(manager.open("FAKE"));assert(responsiveness.elapsed()<100);
    waitUntil([&]{return opened;});assert(heartbeats>=10);assert(OutgoingRoleLease::active());
    // Allow the fake process to install its SIGTERM handler, then exercise kill deadline.
    QElapsedTimer settling;settling.start();waitUntil([&]{return settling.elapsed()>100;});
    responsiveness.restart();manager.close();assert(responsiveness.elapsed()<100);
    waitUntil([&]{return closed;});assert(manager.activeSerial().isEmpty());assert(!OutgoingRoleLease::active());
    opened=false;closed=false;assert(manager.open("FAKE"));manager.close();
    settling.restart();waitUntil([&]{return settling.elapsed()>700;});
    assert(!opened&&manager.activeSerial().isEmpty()&&!OutgoingRoleLease::active());
    heartbeat.stop();
    std::cout << "Phone parsing, path resolution, adb protocol safety, self-filter, arguments and role guard passed\n";
}
