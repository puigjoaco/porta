#include "../app/backend/phonebackend.h"
#include "../app/backend/phonemanager.h"
#include "../app/backend/localroleguard.h"
#include "../app/backend/phonemdns.h"

#include <qmdnsengine/abstractserver.h>
#include <qmdnsengine/dns.h>
#include <qmdnsengine/message.h>
#include <qmdnsengine/query.h>
#include <qmdnsengine/record.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QSettings>
#include <QTemporaryDir>
#include <QElapsedTimer>
#include <QThread>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>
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

template<class Condition> static void waitUntil(Condition condition, int timeout = 6000)
{
    QElapsedTimer timer; timer.start();
    while (!condition() && timer.elapsed() < timeout) { QCoreApplication::processEvents(); QThread::msleep(2); }
    assert(condition());
}

class FakeMdnsServer : public QMdnsEngine::AbstractServer
{
public:
    void sendMessage(const QMdnsEngine::Message&) override {}
    void sendMessageToAll(const QMdnsEngine::Message& message) override {
        for (const auto& query : message.queries()) queries.append(query.name());
    }
    QList<QByteArray> queries;
    void advertise(quint16 port, quint32 ttl = 120, const QByteArray& type = "_adb-tls-connect._tcp.local.") {
        QMdnsEngine::Message message;
        message.setResponse(true);
        QMdnsEngine::Record record;
        const auto instance = "adb-TEST-SERIAL-random." + type;
        record.setName(type); record.setType(QMdnsEngine::PTR); record.setTarget(instance); record.setTtl(ttl);
        message.addRecord(record);
        record = QMdnsEngine::Record();
        record.setName(instance); record.setType(QMdnsEngine::SRV); record.setTarget("test-phone.local.");
        record.setPort(port); record.setTtl(ttl); record.setFlushCache(true); message.addRecord(record);
        record = QMdnsEngine::Record();
        record.setName("test-phone.local."); record.setType(QMdnsEngine::A);
        record.setAddress(QHostAddress("192.0.2.10")); record.setTtl(ttl); record.setFlushCache(true); message.addRecord(record);
        emit messageReceived(message);
    }
};

static void testWirelessDiscovery()
{
    using namespace PhoneBackend;
    assert(wirelessSerial("adb-R5GL65LZKEB-random") == "R5GL65LZKEB");
    assert(wirelessSerial("adb-SERIAL-WITH-DASHES-random._adb-tls-connect._tcp.local.") == "SERIAL-WITH-DASHES");
    assert(wirelessSerial("adb-broken").isEmpty() && wirelessSerial("other-service").isEmpty());
    assert(wirelessEndpoint(QHostAddress("192.0.2.10"), 40000) == "192.0.2.10:40000");
    assert(wirelessEndpoint(QHostAddress("2001:db8::1"), 40000) == "[2001:db8::1]:40000");
    assert(wirelessEndpoint(QHostAddress("fe80::1%eth0"), 40000) == "[fe80::1%eth0]:40000");
    for (const auto& address : {"0.0.0.0", "::", "127.0.0.1", "::1", "224.0.0.251", "255.255.255.255", "fe80::1"})
        assert(wirelessEndpoint(QHostAddress(address), 40000).isEmpty());
    assert(wirelessEndpoint(QHostAddress("192.0.2.10"), 0).isEmpty());

    const WirelessService service{"adb-TEST-SERIAL-random", {"192.0.2.10:40000", "[2001:db8::1]:40000"}};
    auto aliases = parseDevices("adb-TEST-SERIAL-random._adb-tls-connect._tcp device model:Same_Phone\n"
                               "192.0.2.10:40000 device model:Same_Phone\n"
                               "OTHER-SERIAL device model:Same_Phone\n");
    auto unique = deduplicateDevices(aliases, {service});
    assert(unique.size() == 2 && unique[0].serial.contains("._adb-tls-connect._tcp"));
    aliases.prepend({"TEST-SERIAL", "Same Phone", "device", "usb", {}});
    unique = deduplicateDevices(aliases, {service});
    assert(unique.size() == 2 && unique[0].serial == "TEST-SERIAL");
    auto missing = deduplicateDevices(parseDevices("192.0.2.10:40000 device model:Same_Phone\n"), {service});
    missing[0].state = "missing";
    missing.prepend({"adb-TEST-SERIAL-new._adb-tls-connect._tcp", "Same Phone", "device", "wireless", {}});
    assert(deduplicateDevices(missing, {}).size() == 1); // No duplicate retained row after port/name change.
    auto offline = parseDevices("adb-TEST-SERIAL-random._adb-tls-connect._tcp offline\n192.0.2.10:40000 device model:Same_Phone\n");
    assert(deduplicateDevices(offline, {service})[0].state == "device");
    // Unmapped endpoints and identical model names are not proof of identity.
    assert(deduplicateDevices(parseDevices("192.0.2.20:40000 device model:Same_Phone\n192.0.2.21:40000 device model:Same_Phone\n"), {}).size() == 2);

    for (const auto& serial : {QString("adb-TEST-SERIAL-random._adb-tls-connect._tcp"), QString("adb-TEST-SERIAL-random._adb-tls-connect._tcp.local."), QString("192.0.2.10:40000"), QString("TEST-SERIAL")}) {
        ConnectPolicy policy;
        for (const auto& state : {"device", "unauthorized"})
            assert(policy.candidates({service}, parseDevices((serial + ' ' + state + '\n').toUtf8()), 0).isEmpty());
    }
    ConnectPolicy policy;
    assert(policy.candidates({service}, {}, 0) == QStringList{"192.0.2.10:40000"});
    assert(policy.candidates({service}, {}, 3000) == QStringList{"[2001:db8::1]:40000"});
    assert(policy.candidates({service}, {}, 6000).isEmpty());
    assert(policy.candidates({}, {}, 9000).isEmpty());
    assert(policy.candidates({service}, {}, 12000).isEmpty()); // Re-advertisement respects backoff.
    assert(policy.candidates({service}, {}, 30000) == QStringList{"192.0.2.10:40000"});
    const WirelessService newPort{service.name, {"192.0.2.10:40001"}};
    assert(policy.candidates({newPort}, {}, 30001) == newPort.endpoints);
    ConnectPolicy offlinePolicy;
    assert(offlinePolicy.candidates({service}, offline, 0).isEmpty()); // One available transport suffices.
    assert(offlinePolicy.candidates({newPort}, parseDevices("192.0.2.10:40000 offline\n"), 0) == newPort.endpoints);
    ConnectPolicy bounded;
    assert(bounded.candidates({{"one", {"192.0.2.1:1"}}, {"two", {"192.0.2.2:2"}}, {"three", {"192.0.2.3:3"}}}, {}, 0).size() == 2);

    FakeMdnsServer server;
    PhoneMdns mdns;
    mdns.start(&server);
    assert(server.queries.contains("_adb-tls-connect._tcp.local."));
    const auto queryCount = server.queries.size();
    mdns.start(&server);
    assert(server.queries.size() == queryCount);
    server.advertise(40000, 120, "_adb-tls-pairing._tcp.local.");
    QCoreApplication::processEvents();
    assert(mdns.services().isEmpty()); // Never browse pairing or legacy services.
    server.advertise(40000);
    waitUntil([&] { return !mdns.services().isEmpty(); });
    assert(mdns.services()[0].endpoints == QStringList{"192.0.2.10:40000"});
    server.advertise(40001);
    waitUntil([&] { return !mdns.services().isEmpty() && mdns.services()[0].endpoints.contains("192.0.2.10:40001"); });
    assert(!mdns.services()[0].endpoints.contains("192.0.2.10:40000"));
    server.advertise(40001, 0);
    waitUntil([&] { return mdns.services().isEmpty(); });
    server.advertise(40002);
    waitUntil([&] { return !mdns.services().isEmpty(); });
    mdns.stop();
    assert(mdns.services().isEmpty());
    const auto stoppedQueries = server.queries.size();
    server.advertise(40003);
    QCoreApplication::processEvents();
    assert(mdns.services().isEmpty() && server.queries.size() == stoppedQueries);
    mdns.start(&server);
    server.advertise(40004);
    waitUntil([&] { return !mdns.services().isEmpty(); });
    assert(mdns.services()[0].endpoints == QStringList{"192.0.2.10:40004"});
}

static QByteArray readFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return file.readAll();
}

static void testRememberedEndpoints()
{
    using namespace PhoneBackend;
    QSettings().remove("phone/wirelessEndpoints");
    const QString old = "192.0.2.10:40000", fresh = "192.0.2.10:40001";
    {
        ConnectPolicy policy;
        policy.remember("TEST-SERIAL", {old});
        assert(policy.candidates({}, {}, 1000) == QStringList{old});
    }
    ConnectPolicy restored;
    assert(restored.rememberedServices().size() == 1);
    assert(restored.candidates({}, {}, 1001).isEmpty()); // Persisted cooldown.
    assert(restored.candidates({}, {}, 30999).isEmpty());
    assert(restored.candidates({}, {}, 31000) == QStringList{old});
    for (const auto& target : {QString("TEST-SERIAL"), old, QString("adb-TEST-SERIAL-new._adb-tls-connect._tcp")})
        for (const auto& state : {"device", "unauthorized"})
            assert(restored.candidates({}, parseDevices((target + ' ' + state + '\n').toUtf8()), 62000).isEmpty());
    const WirelessService service{"adb-TEST-SERIAL-new", {fresh}};
    assert(restored.candidates({service}, {}, 31001) == QStringList{fresh});
    ConnectPolicy updated;
    assert(updated.rememberedServices()[0].endpoints.contains(old)); // Not forgotten on advertisement alone.
    assert(updated.rememberedServices()[0].endpoints.contains(fresh));
    updated.remember("TEST-SERIAL", {fresh});
    ConnectPolicy confirmed;
    assert(confirmed.rememberedServices()[0].endpoints == QStringList{fresh});
    auto aliases = parseDevices("TEST-SERIAL device usb:1\n192.0.2.10:40001 device\nadb-TEST-SERIAL-new._adb-tls-connect._tcp device\nOTHER device model:Android_device\n");
    const auto unique = deduplicateDevices(aliases, confirmed.rememberedServices());
    assert(unique.size() == 2 && unique[0].serial == "TEST-SERIAL");
    constexpr qint64 month = 30LL * 24 * 60 * 60 * 1000;
    confirmed.connectionFailed(fresh, 100000);
    confirmed.candidates({}, {}, 100000 + month - 1);
    assert(!confirmed.rememberedServices().isEmpty());
    ConnectPolicy failing;
    failing.candidates({}, {}, 100000 + month);
    assert(failing.rememberedServices().isEmpty()); // Failure age survives restart.
    failing.remember("TEST-SERIAL", {fresh});
    failing.connectionFailed(fresh, 100000);
    failing.remember("TEST-SERIAL", {fresh}); // A successful listing resets failure age.
    failing.candidates({}, {}, 100000 + month);
    assert(!failing.rememberedServices().isEmpty());
    failing.remember("TEST-SERIAL", {"not-an-endpoint", "127.0.0.1:5037", "192.0.2.10", "192.0.2.10:0"});
    assert(failing.rememberedServices()[0].endpoints == QStringList{fresh});

    // ro.serialno identity cache avoids re-probing connected endpoints for 15 minutes
    // and invalidates immediately on transport disconnect or transport_id change.
    ConnectPolicy idCache;
    assert(idCache.shouldIdentify(old, 1000));
    idCache.cacheIdentity(old, "TEST-SERIAL", "7", 1000);
    assert(idCache.cachedIdentity(old, 1000 + 30000) == "TEST-SERIAL");
    assert(!idCache.shouldIdentify(old, 1000 + 30000));
    assert(!idCache.shouldIdentify(old, 1000 + 14 * 60 * 1000));
    assert(idCache.shouldIdentify(old, 1000 + 15 * 60 * 1000));
    idCache.cacheIdentity(old, "TEST-SERIAL", "7", 2000000);
    idCache.syncConnectedEndpoints({{old, "Phone", "device", "wireless", {}, "7"}});
    assert(!idCache.cachedIdentity(old, 2005000).isEmpty());
    idCache.syncConnectedEndpoints({{old, "Phone", "device", "wireless", {}, "8"}}); // transport_id changed (reconnect)
    assert(idCache.cachedIdentity(old, 2005000).isEmpty());
    assert(idCache.shouldIdentify(old, 2005000));
    idCache.cacheIdentity(old, "TEST-SERIAL", "8", 2010000);
    idCache.syncConnectedEndpoints({}); // transport dropped
    assert(idCache.cachedIdentity(old, 2011000).isEmpty());
    assert(idCache.shouldIdentify(old, 2011000));
    QSettings().remove("phone/wirelessEndpoints");
}

static void testAdbConnections(const QString& directory)
{
    using namespace PhoneBackend;
    const auto adb = directory + "/fake-connect-adb";
    const auto log = directory + "/adb-commands";
    const auto connected = directory + "/adb-connected";
    const auto originalOverride = qgetenv("PORTA_ADB");
    qputenv("PORTA_ADB", adb.toUtf8());
    qputenv("PORTA_TEST_ADB_LOG", log.toUtf8());
    qputenv("PORTA_TEST_ADB_CONNECTED", connected.toUtf8());
    executable(adb, R"(#!/bin/sh
printf '%s\n' "$*" >> "$PORTA_TEST_ADB_LOG"
case "$1" in
version) echo 'Android Debug Bridge version 1.0.41';;
connect)
    if [ "$PORTA_TEST_ADB_MODE" = hang ]; then exec /bin/sleep 10; fi
    printf '%s\n' "$2" > "$PORTA_TEST_ADB_CONNECTED"
    if [ "$PORTA_TEST_ADB_MODE" = unauthorized ]; then exit 1; fi
    echo connected;;
devices)
    echo 'List of devices attached'
    if [ -f "$PORTA_TEST_ADB_CONNECTED" ]; then
        if [ "$PORTA_TEST_ADB_MODE" = unauthorized ]; then
            echo '192.0.2.10:40000 unauthorized'
        else
            target=$(/bin/cat "$PORTA_TEST_ADB_CONNECTED")
            echo "${target:-192.0.2.10:40000} device model:Test_Phone"
            if [ "$PORTA_TEST_ADB_MODE" != iponly ]; then
                echo 'adb-TEST-SERIAL-random._adb-tls-connect._tcp device model:Test_Phone'
            fi
        fi
    fi;;
-s)
    if [ "$3" = get-serialno ]; then echo "$2";
    elif [ "$3 $4 $5" = 'shell getprop ro.serialno' ]; then echo "${PORTA_TEST_ADB_SERIAL:-TEST-SERIAL}";
    else exit 99; fi;;
*) exit 99;;
esac
)");
    const QVector<WirelessService> services{{"adb-TEST-SERIAL-random", {"192.0.2.10:40000"}}};
    auto policy = std::make_shared<ConnectPolicy>();
    auto result = discover({}, {}, services, policy);
    assert(result.error.isEmpty() && result.adb == adb && result.devices.size() == 1);
    assert(result.devices[0].state == "device" && result.devices[0].serial.contains("._adb-tls-connect._tcp"));
    assert(readFile(log).count("connect 192.0.2.10:40000\n") == 1);
    result = discover({}, {}, services, policy);
    assert(result.devices.size() == 1 && readFile(log).count("connect 192.0.2.10:40000\n") == 1);
    assert(!readFile(log).contains("pair ") && !readFile(log).contains("kill-server"));

    auto persisted = std::make_shared<ConnectPolicy>();
    result = discover({}, {}, {}, persisted); // No advertisement: persisted identity still deduplicates.
    assert(result.devices.size() == 1);
    QFile::remove(connected);
    result = discover({}, {}, {}, std::make_shared<ConnectPolicy>());
    assert(result.devices.isEmpty()); // Cooldown survives a policy restart.
    assert(readFile(log).count("connect 192.0.2.10:40000\n") == 1);

    // Learn an already-connected, authorized IP transport without mDNS at all.
    QSettings().remove("phone/wirelessEndpoints");
    executable(connected, "192.0.2.10:40000\n");
    qputenv("PORTA_TEST_ADB_MODE", "iponly");
    auto liveIpPolicy = std::make_shared<ConnectPolicy>();
    const QByteArray getprop("-s 192.0.2.10:40000 shell getprop ro.serialno\n");
    const int getpropBefore = readFile(log).count(getprop);
    result = discover({}, {}, {}, liveIpPolicy);
    assert(result.devices.size() == 1 && result.devices[0].identity == "serial:TEST-SERIAL");
    assert(readFile(log).contains("-s 192.0.2.10:40000 get-serialno\n"));
    const int getpropCountAfterFirst = readFile(log).count(getprop);
    assert(getpropCountAfterFirst == getpropBefore + 1);
    // Steady-state re-discovery on the same connected transport reuses cached ro.serialno.
    result = discover({}, {}, {}, liveIpPolicy);
    assert(result.devices.size() == 1 && result.devices[0].identity == "serial:TEST-SERIAL");
    assert(readFile(log).count(getprop) == getpropCountAfterFirst);
    QFile::remove(connected);
    result = discover({}, {}, {}, std::make_shared<ConnectPolicy>());
    assert(result.error.isEmpty() && result.devices.size() == 1 && result.devices[0].state == "device");
    assert(readFile(log).count("connect 192.0.2.10:40000\n") == 2); // Remembered-only reconnect.
    // The same endpoint can later belong to another paired phone after DHCP reuse.
    qputenv("PORTA_TEST_ADB_SERIAL", "OTHER-SERIAL");
    result = discover({}, {}, {}, std::make_shared<ConnectPolicy>());
    assert(result.devices[0].identity == "serial:OTHER-SERIAL");
    assert(wirelessSerial(ConnectPolicy().rememberedServices()[0].name) == "OTHER-SERIAL");
    qunsetenv("PORTA_TEST_ADB_SERIAL");
    result = discover({}, {}, {}, std::make_shared<ConnectPolicy>());
    assert(result.devices[0].identity == "serial:TEST-SERIAL");
    qunsetenv("PORTA_TEST_ADB_MODE");
    QFile::remove(connected);
    const QVector<WirelessService> changedPort{{"adb-TEST-SERIAL-new", {"192.0.2.10:40001"}}};
    result = discover({}, {}, changedPort, std::make_shared<ConnectPolicy>());
    assert(result.devices.size() == 1 && result.devices[0].state == "device");
    assert(readFile(log).count("connect 192.0.2.10:40001\n") == 1);
    ConnectPolicy portUpdate;
    assert(portUpdate.rememberedServices()[0].endpoints == QStringList{"192.0.2.10:40001"});
    result = discover({}, {}, {}, std::make_shared<ConnectPolicy>());
    assert(result.devices.size() == 1); // Port/name aliases remain merged without mDNS.
    const auto listedOnly = discover({});
    assert(listedOnly.devices.size() == 1); // CLI deduplication reads the cache without connecting.
    QSettings().remove("phone/wirelessEndpoints");

    QFile::remove(connected);
    QFile::remove(log);
    qputenv("PORTA_TEST_ADB_MODE", "unauthorized");
    auto unauthorizedPolicy = std::make_shared<ConnectPolicy>();
    result = discover({}, {}, services, unauthorizedPolicy);
    assert(result.error.isEmpty() && result.devices.size() == 1 && result.devices[0].state == "unauthorized");
    assert(unauthorizedPolicy->rememberedServices().isEmpty()); // Never enroll an unauthorized advertisement.
    result = discover({}, {}, services, unauthorizedPolicy);
    assert(readFile(log).count("connect 192.0.2.10:40000\n") == 1 && !readFile(log).contains("-s "));
    QFile::remove(connected);
    result = discover({}, {}, services, unauthorizedPolicy);
    assert(result.devices.isEmpty() && readFile(log).count("connect 192.0.2.10:40000\n") == 1);
    QFile::remove(connected);
    QFile::remove(log);
    QSettings().remove("phone/wirelessEndpoints");
    qputenv("PORTA_TEST_ADB_MODE", "hang");
    QElapsedTimer elapsed; elapsed.start();
    result = discover({}, {}, services, std::make_shared<ConnectPolicy>());
    assert(elapsed.elapsed() < 3500 && result.error.isEmpty() && result.devices.isEmpty());
    assert(readFile(log).count("devices -l\n") == 2); // Timed-out connect still relists; no invented rows.
    QFile::remove(log);
    auto cancelled = std::make_shared<std::atomic_bool>(true);
    result = discover({}, cancelled, services, std::make_shared<ConnectPolicy>());
    assert(!QFile::exists(log));
    cancelled->store(false);
    auto rememberedPolicy = std::make_shared<ConnectPolicy>();
    rememberedPolicy->remember("TEST-SERIAL", {"192.0.2.10:40000"});
    auto future = QtConcurrent::run([&] { return discover({}, cancelled, {}, rememberedPolicy); });
    waitUntil([&] { return readFile(log).contains("connect 192.0.2.10:40000\n"); });
    elapsed.restart();
    cancelled->store(true);
    waitUntil([&] { return future.isFinished(); }, 1500);
    assert(elapsed.elapsed() < 1500 && readFile(log).count("devices -l\n") == 1);
    if (originalOverride.isNull()) qunsetenv("PORTA_ADB"); else qputenv("PORTA_ADB", originalOverride);
    qunsetenv("PORTA_TEST_ADB_LOG"); qunsetenv("PORTA_TEST_ADB_CONNECTED"); qunsetenv("PORTA_TEST_ADB_MODE");
    QSettings().remove("phone/wirelessEndpoints");
}

static void testActiveTransport(const QString& adb)
{
    const QString wireless = "adb-ACTIVE-random._adb-tls-connect._tcp";
    executable(adb, ("#!/bin/sh\nif [ \"$1\" = version ]; then echo 'Android Debug Bridge version 1.0.41'; else echo '" +
                     wireless + " device model:Active_Phone'; fi\n").toUtf8());
    PhoneManager manager;
    int refreshes = 0;
    QObject::connect(&manager, &PhoneManager::devicesChanged, &manager, [&] { ++refreshes; });
    manager.setAdbPath(adb);
    waitUntil([&] { return refreshes == 1; });
    bool opened = false;
    QObject::connect(&manager, &PhoneManager::openFinished, &manager,
                     [&](const QString& serial, bool success) { assert(serial == wireless); opened = success; });
    assert(manager.open(wireless));
    waitUntil([&] { return opened; });
    // Attaching USB must keep the row serial used by PcView's Close action.
    executable(adb, ("#!/bin/sh\nif [ \"$1\" = version ]; then echo 'Android Debug Bridge version 1.0.41'; else echo 'ACTIVE device usb:1 model:Active_Phone'; echo '" +
                     wireless + " device model:Active_Phone'; fi\n").toUtf8());
    manager.refresh();
    waitUntil([&] { return refreshes == 2; });
    assert(manager.rowCount() == 1);
    assert(manager.data(manager.index(0), PhoneManager::SerialRole) == manager.activeSerial());
    assert(manager.data(manager.index(0), PhoneManager::TransportRole) == "wireless");
    assert(manager.data(manager.index(0), PhoneManager::StateRole) == "device");
    manager.close();
    waitUntil([&] { return manager.activeSerial().isEmpty(); });
    manager.refresh();
    waitUntil([&] { return refreshes == 3; });
    assert(manager.rowCount() == 1 && manager.data(manager.index(0), PhoneManager::SerialRole) == "ACTIVE");
}

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    // Read-only LAN diagnostic: production mDNS code, no adb or PhoneManager.
    if (application.arguments().contains("--browse")) {
        PhoneMdns mdns;
        QObject::connect(&mdns, &PhoneMdns::servicesChanged, &application, [&] {
            for (const auto& service : mdns.services())
                std::cout << service.name.toStdString() << " _adb-tls-connect._tcp " << service.endpoints.join(',').toStdString() << std::endl;
        });
        mdns.start();
        QTimer::singleShot(8000, &application, &QCoreApplication::quit);
        return application.exec();
    }
    QTemporaryDir temporary;
    assert(temporary.isValid());
    qputenv("XDG_RUNTIME_DIR", temporary.path().toUtf8());
    QCoreApplication::setOrganizationName("PortaTest");
    QCoreApplication::setApplicationName("PhoneBackend");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temporary.path());
    testWirelessDiscovery();
    testRememberedEndpoints();
    testAdbConnections(temporary.path());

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

    const PhoneBackend::Device hostile{"FAKE;echo danger", "Phone's name $(id)", "device", "usb", {}};
    const auto arguments = PhoneBackend::scrcpyArguments(hostile);
    assert(arguments.contains("--serial=" + hostile.serial));
    assert(arguments.contains("--window-title=Porta — " + hostile.model));
    for (const auto& option : {"--video-codec=h264", "--max-size=1280", "--video-bit-rate=8M", "--video-buffer=0", "--no-audio", "--no-mipmaps", "--no-power-on", "--keyboard=sdk", "--mouse=sdk"}) assert(arguments.contains(option));
    // No encoder FPS cap: let Android's display updates follow 60/90/120 Hz
    // and adaptive refresh. Do not force unverified vendor encoders/options or
    // disable scrcpy's built-in resolution fallback on encoding failure.
    for (const auto& argument : arguments) {
        assert(!argument.startsWith("--max-fps="));
        assert(!argument.startsWith("--video-encoder="));
        assert(!argument.startsWith("--video-codec-options="));
        assert(argument != "--no-downsize-on-error");
    }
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
    testActiveTransport(bin + "/active-adb");
    manager.setAdbPath(sdk);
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
    executable(sdk, "#!/bin/sh\nif [ \"$1\" = version ]; then /bin/sleep 0.15; echo 'Android Debug Bridge version 1.0.41'; else echo 'NEW device model:Another_Phone'; fi\n");
    manager.refresh(); manager.stopDiscovery();
    waitUntil([&] { return !manager.discovering(); });
    assert(manager.rowCount() == 1 && manager.data(manager.index(0), PhoneManager::SerialRole) == "FAKE");
    manager.refresh();
    waitUntil([&] { return manager.rowCount() == 2; }); // Manual refresh remains usable after stop.
    heartbeat.stop();
    std::cout << "Phone mDNS, persisted endpoints, retry/cooldown, endpoint updates, deduplication, parsing, path resolution, adb protocol safety, self-filter, arguments and role guard passed\n";
}
