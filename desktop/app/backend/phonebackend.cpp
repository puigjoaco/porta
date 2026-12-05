#include "phonebackend.h"

#include <QDir>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonObject>
#include <QMap>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QSettings>
#include <QTcpSocket>
#include <algorithm>

namespace PhoneBackend {
static QString serviceInstance(QString name)
{
    name.remove(QRegularExpression(QStringLiteral("\\._adb-tls-connect\\._tcp(?:\\.local)?\\.?$")));
    return name;
}

QString wirelessSerial(QString name)
{
    name = serviceInstance(name);
    // Android advertises adb-<ro.serialno>-<random suffix>. Serial numbers may
    // themselves contain hyphens; only remove the final suffix.
    const int suffix = name.lastIndexOf('-');
    return name.startsWith("adb-") && suffix > 4 && suffix < name.size() - 1
            ? name.mid(4, suffix - 4) : QString();
}

QString wirelessEndpoint(const QHostAddress& address, quint16 port)
{
    if (!port || address.isNull() || address.isLoopback() || address.isMulticast() ||
        address == QHostAddress::AnyIPv4 || address == QHostAddress::AnyIPv6 || address == QHostAddress::Broadcast)
        return {};
    if (address.protocol() == QAbstractSocket::IPv4Protocol) return address.toString() + ':' + QString::number(port);
    if (address.protocol() != QAbstractSocket::IPv6Protocol || (address.isLinkLocal() && address.scopeId().isEmpty())) return {};
    return '[' + address.toString() + "]:" + QString::number(port);
}

QVector<Device> deduplicateDevices(const QVector<Device>& devices, const QVector<WirelessService>& services,
                                   const QString& activeSerial)
{
    QHash<QString, QString> identities;
    // Preserve associations for a disappeared/changed endpoint retained as a
    // missing row by PhoneManager. Current advertisements take precedence.
    for (const auto& device : devices)
        if (!device.identity.isEmpty()) identities.insert(device.serial, device.identity);
    for (const auto& service : services) {
        const auto serial = wirelessSerial(service.name);
        if (!serial.isEmpty())
            for (const auto& endpoint : service.endpoints) identities.insert(endpoint, "serial:" + serial);
    }
    QVector<Device> result;
    QHash<QString, int> positions;
    auto rank = [&activeSerial](const Device& device) {
        const int state = device.state == "device" ? 3 : device.state == "unauthorized" ? 2 : device.state == "offline" ? 1 : 0;
        // PcView uses this exact transport serial to offer Close for a running session.
        return (device.serial == activeSerial ? 100 : 0) + state * 10 +
                (device.transport == "usb" ? 2 : device.serial.contains("._adb-tls-connect._tcp") ? 1 : 0);
    };
    for (auto device : devices) {
        const auto serial = wirelessSerial(device.serial);
        device.identity = !serial.isEmpty() ? "serial:" + serial : identities.value(device.serial);
        if (device.identity.isEmpty()) device.identity = (device.transport == "usb" ? "serial:" : "transport:") + device.serial;
        const auto it = positions.constFind(device.identity);
        if (it == positions.cend()) { positions.insert(device.identity, result.size()); result.append(device); }
        else if (rank(device) > rank(result[*it])) result[*it] = device;
    }
    return result;
}

// Only numeric, explicit endpoints are persisted/reconnected; never interpret a
// serial or a corrupted settings value as an adb hostname/default port.
static bool isEndpoint(const QString& endpoint)
{
    const auto match = QRegularExpression(QStringLiteral("^(?:\\[([^]]+)\\]|([^:]+)):(\\d+)$")).match(endpoint);
    bool ok = false;
    const auto port = match.captured(3).toUShort(&ok);
    return match.hasMatch() && ok && wirelessEndpoint(QHostAddress(match.captured(1).isEmpty()
            ? match.captured(2) : match.captured(1)), port) == endpoint;
}

ConnectPolicy::ConnectPolicy()
{
    QSettings settings;
    const int count = settings.beginReadArray("phone/wirelessEndpoints");
    for (int i = 0; i < count; ++i) {
        settings.setArrayIndex(i);
        const auto serial = settings.value("serial").toString();
        const auto address = settings.value("address").toString();
        if (serial.isEmpty() || !isEndpoint(address)) continue;
        m_Remembered.append({serial, address, settings.value("attempted", -1).toLongLong(),
                             settings.value("failedSince", -1).toLongLong()});
    }
    settings.endArray();
}

void ConnectPolicy::save() const
{
    QSettings settings;
    settings.beginWriteArray("phone/wirelessEndpoints", m_Remembered.size());
    for (int i = 0; i < m_Remembered.size(); ++i) {
        settings.setArrayIndex(i);
        const auto& endpoint = m_Remembered[i];
        settings.setValue("serial", endpoint.serial);
        settings.setValue("address", endpoint.address);
        settings.setValue("attempted", endpoint.attempted);
        settings.setValue("failedSince", endpoint.failedSince);
    }
    settings.endArray();
}

void ConnectPolicy::remember(const QString& serial, const QStringList& endpoints)
{
    if (serial.isEmpty() || endpoints.isEmpty()) return;
    QStringList valid;
    for (const auto& endpoint : endpoints)
        if (isEndpoint(endpoint) && !valid.contains(endpoint)) valid.append(endpoint);
    if (valid.isEmpty()) return;
    bool changed = false;
    for (auto it = m_Remembered.begin(); it != m_Remembered.end();) {
        // An authorized endpoint is proof that any previous owner/address is
        // obsolete. Keep only the currently confirmed endpoints for this phone.
        if ((it->serial == serial && !valid.contains(it->address)) ||
            (it->serial != serial && valid.contains(it->address))) {
            it = m_Remembered.erase(it); changed = true;
        }
        else {
            if (it->serial == serial && it->failedSince != -1) { it->failedSince = -1; changed = true; }
            ++it;
        }
    }
    for (const auto& endpoint : valid) {
        bool exists = false;
        for (const auto& entry : std::as_const(m_Remembered)) exists |= entry.serial == serial && entry.address == endpoint;
        if (!exists) { m_Remembered.append({serial, endpoint, m_Attempts.value(endpoint, -1), -1}); changed = true; }
    }
    if (changed) save();
}

void ConnectPolicy::connectionFailed(const QString& endpoint, qint64 now)
{
    for (auto& entry : m_Remembered)
        if (entry.address == endpoint && entry.failedSince == -1) { entry.failedSince = now; save(); break; }
}

QVector<WirelessService> ConnectPolicy::rememberedServices() const
{
    QVector<WirelessService> result;
    for (const auto& endpoint : m_Remembered) {
        const auto name = "adb-" + endpoint.serial + "-remembered";
        auto it = std::find_if(result.begin(), result.end(), [&](const WirelessService& service) { return service.name == name; });
        if (it == result.end()) result.append({name, {endpoint.address}});
        else it->endpoints.append(endpoint.address);
    }
    return result;
}

static constexpr qint64 kIdentityReverifyMs = 15LL * 60 * 1000;
static constexpr qint64 kIdentityRetryCooldownMs = 30LL * 1000;

void ConnectPolicy::syncConnectedEndpoints(const QVector<Device>& devices)
{
    QHash<QString, QString> liveEndpoints;
    for (const auto& device : devices) {
        if (device.state == "device" && device.transport == "wireless" && isEndpoint(device.serial)) {
            liveEndpoints.insert(device.serial, device.transportId);
        }
    }
    for (auto it = m_CachedIdentities.begin(); it != m_CachedIdentities.end();) {
        const auto liveIt = liveEndpoints.constFind(it.key());
        if (liveIt == liveEndpoints.cend() ||
            (!liveIt.value().isEmpty() && !it.value().transportId.isEmpty() && liveIt.value() != it.value().transportId)) {
            m_IdentityAttempts.remove(it.key());
            it = m_CachedIdentities.erase(it);
        } else {
            ++it;
        }
    }
}

QString ConnectPolicy::cachedIdentity(const QString& endpoint, qint64 now) const
{
    const auto it = m_CachedIdentities.constFind(endpoint);
    if (it == m_CachedIdentities.cend()) return {};
    if (it->verifiedAt >= 0 && now >= it->verifiedAt && now - it->verifiedAt < kIdentityReverifyMs) {
        return it->serial;
    }
    return {};
}

void ConnectPolicy::cacheIdentity(const QString& endpoint, const QString& serial, const QString& transportId, qint64 now)
{
    if (endpoint.isEmpty() || serial.isEmpty()) return;
    m_CachedIdentities.insert(endpoint, {serial, transportId, now});
    m_IdentityAttempts.insert(endpoint, now);
}

bool ConnectPolicy::shouldIdentify(const QString& endpoint, qint64 now)
{
    if (!cachedIdentity(endpoint, now).isEmpty()) return false;
    for (auto it = m_IdentityAttempts.begin(); it != m_IdentityAttempts.end();)
        if (now - it.value() >= kIdentityReverifyMs) it = m_IdentityAttempts.erase(it); else ++it;
    if (m_IdentityAttempts.contains(endpoint) && now >= m_IdentityAttempts.value(endpoint) &&
        now - m_IdentityAttempts.value(endpoint) < kIdentityRetryCooldownMs) return false;
    m_IdentityAttempts.insert(endpoint, now);
    return true;
}

QStringList ConnectPolicy::candidates(const QVector<WirelessService>& services, const QVector<Device>& devices, qint64 now)
{
    bool changed = false;
    for (auto it = m_Remembered.begin(); it != m_Remembered.end();)
        if (it->failedSince >= 0 && now - it->failedSince >= 30LL * 24 * 60 * 60 * 1000) {
            it = m_Remembered.erase(it); changed = true;
        }
        else ++it;
    // A fresh advertisement can update an enrolled phone even before connecting
    // to its new port. Keep the old address until a new one is authorized.
    for (const auto& service : services) {
        const auto serial = wirelessSerial(service.name);
        bool known = false;
        for (const auto& entry : std::as_const(m_Remembered)) known |= entry.serial == serial;
        if (!known) continue;
        for (const auto& address : service.endpoints) {
            bool exists = false;
            for (const auto& entry : std::as_const(m_Remembered)) exists |= entry.address == address;
            if (!exists && isEndpoint(address)) { m_Remembered.append({serial, address, -1, -1}); changed = true; }
        }
    }
    auto combined = services;
    for (const auto& remembered : rememberedServices()) {
        auto it = std::find_if(combined.begin(), combined.end(), [&](const WirelessService& service) {
            return wirelessSerial(service.name) == wirelessSerial(remembered.name);
        });
        if (it == combined.end()) combined.append(remembered);
        else for (const auto& endpoint : remembered.endpoints)
            if (!it->endpoints.contains(endpoint)) it->endpoints.append(endpoint);
    }
    for (auto it = m_Attempts.begin(); it != m_Attempts.end();)
        if (now - it.value() >= 300000) it = m_Attempts.erase(it); else ++it;
    const auto identified = deduplicateDevices(devices, combined);
    QStringList result;
    for (const auto& service : combined) {
        bool listed = false;
        const auto serial = wirelessSerial(service.name);
        for (const auto& device : identified) {
            if (device.state == "offline" || device.state == "missing") continue;
            listed |= service.endpoints.contains(device.serial) ||
                    (device.serial.contains("._adb-tls-connect._tcp") && serviceInstance(device.serial) == serviceInstance(service.name)) ||
                    (!serial.isEmpty() && device.identity == "serial:" + serial);
        }
        if (listed) continue;
        for (const auto& endpoint : service.endpoints) {
            qint64 attempted = m_Attempts.value(endpoint, -1);
            for (const auto& entry : std::as_const(m_Remembered))
                if (entry.address == endpoint) attempted = qMax(attempted, entry.attempted);
            // Clock rollback must not cause an unbounded cooldown.
            if (endpoint.isEmpty() || result.contains(endpoint) ||
                (attempted >= 0 && now >= attempted && now - attempted < 30000)) continue;
            m_Attempts.insert(endpoint, now);
            for (auto& entry : m_Remembered)
                if (entry.address == endpoint) { entry.attempted = now; changed = true; }
            result.append(endpoint);
            break;
        }
        if (result.size() == 2) break;
    }
    if (changed) save();
    return result;
}

QVector<Device> parseDevices(const QByteArray& output)
{
    QVector<Device> devices;
    const QRegularExpression whitespace(QStringLiteral("\\s+"));
    for (const QString& line : QString::fromUtf8(output).split('\n')) {
        const auto tokens = line.trimmed().split(whitespace, Qt::SkipEmptyParts);
        if (tokens.size() < 2 || tokens[0] == "List" || tokens[0].startsWith('*')) continue;
        if (tokens[1] != "device" && tokens[1] != "unauthorized" && tokens[1] != "offline") continue;
        Device device{tokens[0], QString(), tokens[1], QStringLiteral("usb"), {}, {}};
        for (int i = 2; i < tokens.size(); ++i) {
            if (tokens[i].startsWith("model:")) device.model = tokens[i].mid(6).replace('_', ' ');
            else if (tokens[i].startsWith("transport_id:")) device.transportId = tokens[i].mid(13);
        }
        if (device.model.isEmpty()) device.model = QStringLiteral("Android device");
        if (device.serial.contains("._adb-tls-connect._tcp")) device.transport = QStringLiteral("wireless");
        else if (device.serial.startsWith("emulator-")) device.transport = QStringLiteral("emulator");
        else if (device.serial.contains(':')) device.transport = QStringLiteral("wireless");
        devices.append(device);
    }
    return devices;
}

QJsonArray devicesJson(const QVector<Device>& devices)
{
    QJsonArray result;
    for (const auto& device : devices) {
        result.append(QJsonObject{{"serial", device.serial}, {"name", device.model}, {"state", device.state},
                                  {"transport", device.transport}, {"available", device.state == "device" && device.transport != "emulator"}});
    }
    return result;
}

QString resolveAdb(const QString& configured, const QProcessEnvironment& environment,
                   const QString& home, QString* error)
{
    error->clear();
    const QString override = environment.value("PORTA_ADB").trimmed();
    QString selection = override.isEmpty() ? configured.trimmed() : override;
    if (selection.isEmpty()) selection = environment.value("ADB").trimmed();
    const auto paths = environment.value("PATH").split(QDir::listSeparator(), Qt::SkipEmptyParts);
    auto executable = [&paths](QString name) {
        if (QDir::isAbsolutePath(name)) {
            const QFileInfo info(name);
            return info.isFile() && info.isExecutable() ? info.absoluteFilePath() : QString();
        }
        // QStandardPaths treats an empty list as the real PATH, which would
        // defeat explicit environment resolution (and tests).
        return paths.isEmpty() ? QString() : QStandardPaths::findExecutable(name, paths);
    };
    if (!selection.isEmpty()) {
        const QString path = executable(selection.startsWith("~/") ? home + selection.mid(1) : selection);
        if (path.isEmpty()) *error = QStringLiteral("Configured adb is not executable: %1").arg(selection);
        return path;
    }
    QString path = executable(QStringLiteral("adb"));
    if (path.isEmpty()) path = executable(home + QStringLiteral("/Android/Sdk/platform-tools/adb"));
    if (path.isEmpty()) *error = QStringLiteral("adb was not found. Set PhoneManager.adbPath or PORTA_ADB to Android SDK platform-tools/adb.");
    return path;
}

QStringList scrcpyArguments(const Device& device)
{
    // H.264 hardware encoding is widely available; AV1 is software-only on
    // some current phones. Leave max-fps unset: scrcpy 3.3.4 captures display
    // updates at their native, variable rate (including 120 Hz) without a stale
    // cap when adaptive refresh changes. Keep Android's default encoder and
    // scrcpy's downsize-on-error fallback; vendor codec keys are not portable.
    // No display queue or automatic power-state changes.
    return {"--serial=" + device.serial, "--window-title=Porta — " + device.model,
            "--video-codec=h264", "--max-size=1280", "--video-bit-rate=8M",
            "--video-buffer=0", "--no-audio", "--keyboard=sdk", "--mouse=sdk",
            "--no-mipmaps", "--no-power-on", "--no-clipboard-autosync",
            "--shortcut-mod=lalt,lsuper", "--print-fps"};
}

QString commandLine(const QString& program, const QStringList& arguments, const QString& adb)
{
    auto quote = [](QString value) { return "'" + value.replace("'", "'\\''") + "'"; };
    QString result = "ADB=" + quote(adb) + " " + quote(program);
    for (const auto& argument : arguments) result += " " + quote(argument);
    return result;
}

bool checkAdbServer(const QString& adb, const QProcessEnvironment& environment, QString* error)
{
    error->clear();
    // Custom/remote adb servers need their own protocol probe. Refuse instead
    // of accidentally checking one server and letting adb restart another.
    if ((!environment.value("ADB_SERVER_SOCKET").isEmpty() &&
         environment.value("ADB_SERVER_SOCKET") != "tcp:127.0.0.1:5037") ||
        (!environment.value("ANDROID_ADB_SERVER_ADDRESS").isEmpty() &&
         environment.value("ANDROID_ADB_SERVER_ADDRESS") != "127.0.0.1") ||
        (!environment.value("ANDROID_ADB_SERVER_PORT").isEmpty() &&
         environment.value("ANDROID_ADB_SERVER_PORT") != "5037")) {
        *error = QStringLiteral("Custom adb server endpoints are unsupported; Porta will not risk restarting a different adb server.");
        return false;
    }
    QProcess version;
    version.setProcessEnvironment(environment);
    version.start(adb, {"version"});
    if (!version.waitForFinished(2000) || version.exitStatus() != QProcess::NormalExit || version.exitCode() != 0) {
        version.kill(); version.waitForFinished(1000);
        *error = QStringLiteral("Unable to read the configured adb version.");
        return false;
    }
    const auto clientVersion = version.readAllStandardOutput();
    const auto match = QRegularExpression(QStringLiteral("Android Debug Bridge version 1\\.0\\.(\\d+)"))
                           .match(QString::fromUtf8(clientVersion));
    if (!match.hasMatch()) {
        *error = QStringLiteral("Unrecognized adb protocol version; refusing to contact the server.");
        return false;
    }
    QTcpSocket socket;
    socket.connectToHost(QHostAddress::LocalHost, 5037);
    if (!socket.waitForConnected(500)) {
        // Only a refused connection is proof there is no running server.
        if (socket.error() == QAbstractSocket::ConnectionRefusedError) return true;
        *error = QStringLiteral("Cannot safely inspect the running adb server.");
        return false;
    }
    socket.write("000chost:version");
    socket.flush();
    QByteArray reply;
    while (reply.size() < 12 && socket.waitForReadyRead(500)) reply += socket.readAll();
    return compatibleAdbProtocol(clientVersion, reply, error);
}

bool compatibleAdbProtocol(const QByteArray& clientVersion, const QByteArray& reply, QString* error)
{
    error->clear();
    const auto match = QRegularExpression(QStringLiteral("Android Debug Bridge version 1\\.0\\.(\\d+)"))
                           .match(QString::fromUtf8(clientVersion));
    bool lengthOk = false, protocolOk = false;
    const int length = reply.mid(4, 4).toInt(&lengthOk, 16);
    const int protocol = reply.mid(8, 4).toInt(&protocolOk, 16);
    if (!match.hasMatch() || reply.size() != 12 || !reply.startsWith("OKAY") || !lengthOk || length != 4 || !protocolOk) {
        *error = QStringLiteral("Cannot safely identify the running adb server protocol.");
        return false;
    }
    if (protocol != match.captured(1).toInt()) {
        *error = QStringLiteral("The configured adb and running server have different protocol versions. Select the adb used by the running server; Porta will not restart it.");
        return false;
    }
    return true;
}

static bool runAdb(const QString& adb, const QProcessEnvironment& environment, const QStringList& arguments,
                   int timeout, const std::shared_ptr<std::atomic_bool>& cancelled, QByteArray* output, QString* error)
{
    if (cancelled && cancelled->load()) return false;
    QProcess process;
    process.setProcessEnvironment(environment);
    process.start(adb, arguments);
    // Discovery is background work, not a reason to retain a closed client.
    // Short waits let shutdown cancel even a wedged adb process.
    QElapsedTimer elapsed;
    elapsed.start();
    while (process.state() != QProcess::NotRunning && elapsed.elapsed() < timeout &&
           !(cancelled && cancelled->load())) {
        process.waitForFinished(50);
    }
    if (process.state() != QProcess::NotRunning) {
        process.kill(); process.waitForFinished(1000);
        *error = QStringLiteral("adb %1 timed out.").arg(arguments.first());
    }
    else if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        *error = QStringLiteral("adb %1 failed: %2").arg(arguments.first(), QString::fromUtf8(process.readAllStandardError()).trimmed());
    }
    else { *output = process.readAllStandardOutput(); return true; }
    return false;
}

static QString endpointSerial(const QString& endpoint, const QVector<WirelessService>& services)
{
    for (const auto& service : services)
        if (service.endpoints.contains(endpoint)) return wirelessSerial(service.name);
    return {};
}

static void rememberAuthorized(const QString& adb, const QProcessEnvironment& environment,
                               QVector<Device>& devices, const QVector<WirelessService>& services,
                               const std::shared_ptr<ConnectPolicy>& policy, qint64 now, int& probes,
                               const std::shared_ptr<std::atomic_bool>& cancelled)
{
    const auto remembered = policy->rememberedServices();
    QMap<QString, QStringList> confirmed;
    for (auto& device : devices) {
        if (cancelled && cancelled->load()) return;
        if (device.state != "device" || device.transport != "wireless") continue;
        auto serial = wirelessSerial(device.serial);
        if (serial.isEmpty()) serial = endpointSerial(device.serial, services);
        const bool advertised = !serial.isEmpty();
        if (serial.isEmpty()) serial = policy->cachedIdentity(device.serial, now);
        if (serial.isEmpty()) serial = endpointSerial(device.serial, remembered);
        // DHCP can reuse an address for another authorized phone, but only after
        // the old adb transport drops. Cache ro.serialno for the live transport
        // (dropped or new transport_id: probe again) and re-verify every 15 min.
        // Failed reads keep the prior association.
        if (!advertised && isEndpoint(device.serial) && probes < 2 && policy->shouldIdentify(device.serial, now)) {
            QString probedSerial;
            ++probes;
            QByteArray output;
            QString error;
            if (!checkAdbServer(adb, environment, &error)) continue;
            if (runAdb(adb, environment, {"-s", device.serial, "get-serialno"}, 2000, cancelled, &output, &error)) {
                const auto reported = QString::fromUtf8(output).trimmed();
                probedSerial = wirelessSerial(reported);
                if (probedSerial.isEmpty() && reported != "unknown" &&
                    QRegularExpression(QStringLiteral("^[A-Za-z0-9_.-]+$")).match(reported).hasMatch()) probedSerial = reported;
            }
            // adb commonly returns the IP transport itself for get-serialno.
            // ro.serialno is the stable Android serial used in its TLS instance.
            if (probedSerial.isEmpty() && !(cancelled && cancelled->load()) && checkAdbServer(adb, environment, &error) &&
                runAdb(adb, environment, {"-s", device.serial, "shell", "getprop", "ro.serialno"}, 2000, cancelled, &output, &error)) {
                const auto reported = QString::fromUtf8(output).trimmed();
                if (reported != "unknown" && QRegularExpression(QStringLiteral("^[A-Za-z0-9_.-]+$")).match(reported).hasMatch()) probedSerial = reported;
            }
            if (!probedSerial.isEmpty()) {
                serial = probedSerial;
                policy->cacheIdentity(device.serial, probedSerial, device.transportId, now);
            }
        }
        if (serial.isEmpty()) continue;
        device.identity = "serial:" + serial;
        auto& endpoints = confirmed[serial];
        if (isEndpoint(device.serial) && !endpoints.contains(device.serial)) endpoints.append(device.serial);
        for (const auto& service : services)
            if (wirelessSerial(service.name) == serial)
                for (const auto& endpoint : service.endpoints)
                    if (!endpoints.contains(endpoint)) endpoints.append(endpoint);
    }
    if (cancelled && cancelled->load()) return;
    for (auto it = confirmed.cbegin(); it != confirmed.cend(); ++it) policy->remember(it.key(), it.value());
}

Discovery discover(const QString& configured, const std::shared_ptr<std::atomic_bool>& cancelled,
                   const QVector<WirelessService>& services, const std::shared_ptr<ConnectPolicy>& policy,
                   const QString& activeSerial)
{
    Discovery result;
    const auto environment = QProcessEnvironment::systemEnvironment();
    if (cancelled && cancelled->load()) return result;
    result.adb = resolveAdb(configured, environment, QDir::homePath(), &result.error);
    if (result.adb.isEmpty() || !checkAdbServer(result.adb, environment, &result.error)) return result;
    QByteArray output;
    if (!runAdb(result.adb, environment, {"devices", "-l"}, 5000, cancelled, &output, &result.error)) return result;
    result.devices = parseDevices(output);
    if (policy && !(cancelled && cancelled->load())) {
        const auto now = QDateTime::currentMSecsSinceEpoch();
        int probes = 0;
        policy->syncConnectedEndpoints(result.devices);
        rememberAuthorized(result.adb, environment, result.devices, services, policy, now, probes, cancelled);
        if (cancelled && cancelled->load()) return result;
        const auto endpoints = policy->candidates(services, result.devices, now);
        for (const auto& endpoint : endpoints) {
            if (cancelled && cancelled->load()) break;
            if (!checkAdbServer(result.adb, environment, &result.error)) return result;
            // Connection/authentication failures do not create synthetic rows or
            // initiate pairing. Only the subsequent adb listing defines state.
            QString connectError;
            runAdb(result.adb, environment, {"connect", endpoint}, 2000, cancelled, &output, &connectError);
        }
        if (!endpoints.isEmpty() && !(cancelled && cancelled->load())) {
            if (!checkAdbServer(result.adb, environment, &result.error)) return result;
            if (runAdb(result.adb, environment, {"devices", "-l"}, 5000, cancelled, &output, &result.error)) {
                result.devices = parseDevices(output);
                policy->syncConnectedEndpoints(result.devices);
                rememberAuthorized(result.adb, environment, result.devices, services, policy, now, probes, cancelled);
                auto associations = policy->rememberedServices();
                associations += services;
                const auto identified = deduplicateDevices(result.devices, associations);
                for (const auto& endpoint : endpoints) {
                    bool authorized = false;
                    const auto serial = endpointSerial(endpoint, associations);
                    for (const auto& device : identified)
                        authorized |= device.state == "device" && (device.serial == endpoint ||
                                (!serial.isEmpty() && device.identity == "serial:" + serial));
                    if (!authorized && !(cancelled && cancelled->load())) policy->connectionFailed(endpoint, now);
                }
            }
        }
    }
    // Listing-only callers also use persisted identities, without attempting a
    // connection or probing devices.
    auto associations = policy ? policy->rememberedServices() : ConnectPolicy().rememberedServices();
    associations += services;
    result.devices = deduplicateDevices(result.devices, associations, activeSerial);
    return result;
}
}
