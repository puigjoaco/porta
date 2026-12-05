#include "nvcomputer.h"
#include "nvapp.h"
#include "settings/compatfetcher.h"

#include <exception>

#include <QUdpSocket>
#include <QHostInfo>
#include <QNetworkInterface>
#include <QNetworkProxy>
#include <QTimer>

#define SER_NAME "hostname"
#define SER_UUID "uuid"
#define SER_MAC "mac"
#define SER_LOCALADDR "localaddress"
#define SER_LOCALPORT "localport"
#define SER_REMOTEADDR "remoteaddress"
#define SER_REMOTEPORT "remoteport"
#define SER_MANUALADDR "manualaddress"
#define SER_MANUALPORT "manualport"
#define SER_IPV6ADDR "ipv6address"
#define SER_IPV6PORT "ipv6port"
#define SER_APPLIST "apps"
#define SER_SRVCERT "srvcert"
#define SER_CUSTOMNAME "customname"
#define SER_NVIDIASOFTWARE "nvidiasw"
#define SER_PORTAHOST "portahost"

NvComputer::NvComputer(QSettings& settings)
{
    this->name = settings.value(SER_NAME).toString();
    this->uuid = settings.value(SER_UUID).toString();
    this->hasCustomName = settings.value(SER_CUSTOMNAME).toBool();
    this->macAddress = settings.value(SER_MAC).toByteArray();
    this->localAddress = NvAddress(settings.value(SER_LOCALADDR).toString(),
                                   settings.value(SER_LOCALPORT, QVariant(DEFAULT_HTTP_PORT)).toUInt());
    this->remoteAddress = NvAddress(settings.value(SER_REMOTEADDR).toString(),
                                    settings.value(SER_REMOTEPORT, QVariant(DEFAULT_HTTP_PORT)).toUInt());
    this->ipv6Address = NvAddress(settings.value(SER_IPV6ADDR).toString(),
                                  settings.value(SER_IPV6PORT, QVariant(DEFAULT_HTTP_PORT)).toUInt());
    this->manualAddress = NvAddress(settings.value(SER_MANUALADDR).toString(),
                                    settings.value(SER_MANUALPORT, QVariant(DEFAULT_HTTP_PORT)).toUInt());
    this->serverCert = QSslCertificate(settings.value(SER_SRVCERT).toByteArray());
    this->isNvidiaServerSoftware = settings.value(SER_NVIDIASOFTWARE).toBool();
    this->isPortaHost = settings.value(SER_PORTAHOST, false).toBool();

    int appCount = settings.beginReadArray(SER_APPLIST);
    this->appList.reserve(appCount);
    for (int i = 0; i < appCount; i++) {
        settings.setArrayIndex(i);

        NvApp app(settings);
        this->appList.append(app);
    }
    settings.endArray();
    sortAppList();

    this->currentGameId = 0;
    this->pairState = PS_UNKNOWN;
    this->state = CS_UNKNOWN;
    this->gfeVersion = nullptr;
    this->appVersion = nullptr;
    this->maxLumaPixelsHEVC = 0;
    this->serverCodecModeSupport = 0;
    this->pendingQuit = false;
    this->gpuModel = nullptr;
    this->isSupportedServerVersion = true;
    this->externalPort = this->remoteAddress.port();
    this->activeHttpsPort = 0;
}

namespace {
bool privateV4(const QHostAddress& address)
{
    return address.isInSubnet(QHostAddress("10.0.0.0"), 8) ||
           address.isInSubnet(QHostAddress("172.16.0.0"), 12) ||
           address.isInSubnet(QHostAddress("192.168.0.0"), 16);
}

QString queryIdentity(NvHTTP& http, const QSslCertificate& certificate, const QString& uuid, bool& mismatch,
                      const std::function<bool()>& stopping)
{
    if (stopping) QObject::connect(&http, &NvHTTP::requestStarted, &http, [stopping](QNetworkReply* reply) {
        auto* timer = new QTimer(reply);
        QObject::connect(timer, &QTimer::timeout, reply, [reply, stopping] {
            if (stopping()) reply->abort();
        });
        timer->start(25);
        if (stopping()) reply->abort();
    });

    // The caller passes a known HTTPS port only for an online paired host: poll
    // pinned HTTPS directly instead of plain HTTP + HTTPS on every cycle.
    if (!certificate.isNull() && http.httpsPort() != 0) {
        std::exception_ptr httpsFailure;
        try {
            http.setServerCert(certificate);
            auto info = http.getServerInfo(NvHTTP::NVLL_NONE, true, /*allowHttpFallback=*/false);
            mismatch = NvHTTP::getXmlString(info, "uniqueid") != uuid;
            return info;
        } catch (const QtNetworkReplyException& e) {
            // A timeout means the endpoint is not answering: a second (HTTP)
            // timeout would only delay offline detection. Fast failures fall
            // through to the HTTP identity check below.
            if ((stopping && stopping()) || e.getError() == QNetworkReply::TimeoutError) throw;
            httpsFailure = std::current_exception();
        } catch (...) {
            if (stopping && stopping()) throw;
            httpsFailure = std::current_exception();
        }
        {
            // Fall back to HTTP only to detect a different PC on this endpoint
            // (so it can be rejected) or a changed HTTPS port after host restart.
            // Never accept plain HTTP if the UUID matches and the pinned TLS check failed.
            const uint16_t failedHttpsPort = http.httpsPort();
            http.setServerCert({});
            http.setHttpsPort(0);
            auto httpInfo = http.getServerInfo(NvHTTP::NVLL_NONE, true);
            mismatch = NvHTTP::getXmlString(httpInfo, "uniqueid") != uuid;
            if (mismatch) return httpInfo;
            if (http.httpsPort() == failedHttpsPort) std::rethrow_exception(httpsFailure);
            http.setServerCert(certificate);
            auto info = http.getServerInfo(NvHTTP::NVLL_NONE, true, /*allowHttpFallback=*/false);
            mismatch = NvHTTP::getXmlString(info, "uniqueid") != uuid;
            return info;
        }
    }

    auto info = http.getServerInfo(NvHTTP::NVLL_NONE, true);
    mismatch = NvHTTP::getXmlString(info, "uniqueid") != uuid;
    if (!mismatch && !certificate.isNull()) {
        http.setServerCert(certificate);
        info = http.getServerInfo(NvHTTP::NVLL_NONE, true, /*allowHttpFallback=*/false);
        mismatch = NvHTTP::getXmlString(info, "uniqueid") != uuid;
    }
    return info;
}

bool physicalLan(const NvAddress& endpoint)
{
    const QHostAddress address(endpoint.address());
    if (address.isNull()) return false;
    for (const auto& nic : QNetworkInterface::allInterfaces()) {
        if (!(nic.flags() & QNetworkInterface::IsUp) ||
            (nic.flags() & (QNetworkInterface::IsLoopBack | QNetworkInterface::IsPointToPoint))) continue;
        if (nic.type() != QNetworkInterface::Ethernet && nic.type() != QNetworkInterface::Wifi) continue;
        for (const auto& entry : nic.addressEntries())
            if (entry.prefixLength() > 0 && address.isInSubnet(entry.ip(), entry.prefixLength())) return true;
    }
    return false;
}
}

void NvComputer::rejectAddress(NvAddress address)
{
    QWriteLocker guard(&lock);
    for (auto* learned : {&localAddress, &remoteAddress, &ipv6Address, &activeAddress, &advertisedRemoteAddress})
        if (*learned == address) *learned = NvAddress();
    if (!rejectedAddresses.contains(address)) rejectedAddresses.append(address);
}

bool NvComputer::pollAddress(NvAddress address, QNetworkAccessManager* manager, bool& changed,
                             const std::function<bool()>& stopping)
{
    QSslCertificate certificate;
    bool nvidia;
    QString expectedUuid, expectedName;
    uint16_t knownHttpsPort = 0;
    {
        QReadLocker guard(&lock);
        certificate = serverCert;
        nvidia = isNvidiaServerSoftware;
        expectedUuid = uuid;
        expectedName = name;
        // Sunshine-derived hosts place HTTPS at a fixed offset from the HTTP
        // port, so an endpoint with the active HTTP port shares its HTTPS port.
        // Only while online: an offline or unknown host starts with HTTP, which
        // also rediscovers a changed HTTPS port.
        if (state == CS_ONLINE && !certificate.isNull() && activeHttpsPort != 0 && !activeAddress.isNull() &&
            address.port() == activeAddress.port()) {
            knownHttpsPort = activeHttpsPort;
        }
    }
    // Without a known HTTPS port, check HTTP identity before TLS: another host's
    // pinned certificate would otherwise fail first and leave a stale wrong
    // endpoint in the poll list.
    NvHTTP http(address, knownHttpsPort, knownHttpsPort ? certificate : QSslCertificate{}, !nvidia, manager);
    try {
        bool mismatch;
        const auto info = queryIdentity(http, certificate, expectedUuid, mismatch, stopping);
        if (mismatch) {
            qInfo() << "Discarding address for unexpected PC" << NvHTTP::getXmlString(info, "hostname") << "looking for" << expectedName;
            rejectAddress(address);
            changed = true;
            return false;
        }
        NvComputer response(http, info);
        // This endpoint has now proven ownership, even if ExternalIP is absent.
        {
            QReadLocker guard(&lock);
            if (address == remoteAddress || address == advertisedRemoteAddress) response.remoteAddress = address;
        }
        changed |= update(response);
        return true;
    } catch (...) { return false; }
}

void NvComputer::probeRemoteAddress(QNetworkAccessManager* manager, bool& changed,
                                    const std::function<bool()>& stopping)
{
    NvAddress candidate;
    QSslCertificate certificate;
    QString expectedUuid;
    bool nvidia;
    {
        QWriteLocker guard(&lock);
        candidate = advertisedRemoteAddress;
        if (candidate.isNull() || candidate == remoteAddress || candidate == lastProbedRemoteAddress ||
            rejectedAddresses.contains(candidate)) return;
        lastProbedRemoteAddress = candidate;
        certificate = serverCert;
        expectedUuid = uuid;
        nvidia = isNvidiaServerSoftware;
    }
    // Probe an advertisement once while the known-good endpoint is reachable.
    // A hairpin/NAT failure must not change its online state or active endpoint.
    NvHTTP http(candidate, 0, {}, !nvidia, manager);
    try {
        bool mismatch;
        queryIdentity(http, certificate, expectedUuid, mismatch, stopping);
        if (mismatch) {
            rejectAddress(candidate);
            changed = true;
            return;
        }
        QWriteLocker guard(&lock);
        if (advertisedRemoteAddress == candidate && remoteAddress != candidate) {
            remoteAddress = candidate;
            changed = true;
        }
    } catch (...) { /* Keep the candidate for fallback, but never persist it. */ }
}

bool NvComputer::pollAddresses(QNetworkAccessManager* manager, bool& changed,
                              const std::function<bool()>& stopping)
{
    for (const auto& address : uniqueAddresses()) {
        if (stopping && stopping()) return false;
        if (pollAddress(address, manager, changed, stopping)) return true;
    }
    return false;
}

void NvComputer::serialize(QSettings& settings, bool serializeApps) const
{
    QReadLocker lock(&this->lock);

    settings.setValue(SER_NAME, name);
    settings.setValue(SER_CUSTOMNAME, hasCustomName);
    settings.setValue(SER_UUID, uuid);
    settings.setValue(SER_MAC, macAddress);
    settings.setValue(SER_LOCALADDR, localAddress.address());
    settings.setValue(SER_LOCALPORT, localAddress.port());
    settings.setValue(SER_REMOTEADDR, remoteAddress.address());
    settings.setValue(SER_REMOTEPORT, remoteAddress.port());
    settings.setValue(SER_IPV6ADDR, ipv6Address.address());
    settings.setValue(SER_IPV6PORT, ipv6Address.port());
    settings.setValue(SER_MANUALADDR, manualAddress.address());
    settings.setValue(SER_MANUALPORT, manualAddress.port());
    settings.setValue(SER_SRVCERT, serverCert.toPem());
    settings.setValue(SER_NVIDIASOFTWARE, isNvidiaServerSoftware);
    settings.setValue(SER_PORTAHOST, isPortaHost);

    // Avoid deleting an existing applist if we couldn't get one
    if (!appList.isEmpty() && serializeApps) {
        settings.remove(SER_APPLIST);
        settings.beginWriteArray(SER_APPLIST);
        for (int i = 0; i < appList.count(); i++) {
            settings.setArrayIndex(i);
            appList.at(i).serialize(settings);
        }
        settings.endArray();
    }
}

bool NvComputer::isEqualSerialized(const NvComputer &that) const
{
    return this->name == that.name &&
           this->hasCustomName == that.hasCustomName &&
           this->uuid == that.uuid &&
           this->macAddress == that.macAddress &&
           this->localAddress == that.localAddress &&
           this->remoteAddress == that.remoteAddress &&
           this->ipv6Address == that.ipv6Address &&
           this->manualAddress == that.manualAddress &&
           this->serverCert == that.serverCert &&
           this->isNvidiaServerSoftware == that.isNvidiaServerSoftware &&
           this->isPortaHost == that.isPortaHost &&
           this->appList == that.appList;
}

void NvComputer::sortAppList()
{
    std::stable_sort(appList.begin(), appList.end(), [](const NvApp& app1, const NvApp& app2) {
       return app1.name.toLower() < app2.name.toLower();
    });
}

NvComputer::NvComputer(NvHTTP& http, QString serverInfo)
{
    this->serverCert = http.serverCert();

    this->hasCustomName = false;
    this->name = NvHTTP::getXmlString(serverInfo, "hostname");
    if (this->name.isEmpty()) {
        this->name = "UNKNOWN";
    }

    this->uuid = NvHTTP::getXmlString(serverInfo, "uniqueid");
    QString newMacString = NvHTTP::getXmlString(serverInfo, "mac");
    if (newMacString != "00:00:00:00:00:00") {
        QStringList macOctets = newMacString.split(':');
        for (const QString& macOctet : std::as_const(macOctets)) {
            this->macAddress.append((char) macOctet.toInt(nullptr, 16));
        }
    }

    QString codecSupport = NvHTTP::getXmlString(serverInfo, "ServerCodecModeSupport");
    if (!codecSupport.isEmpty()) {
        this->serverCodecModeSupport = codecSupport.toInt();
    }
    else {
        // Assume H.264 is always supported
        this->serverCodecModeSupport = SCM_H264;
    }

    QString maxLumaPixelsHEVC = NvHTTP::getXmlString(serverInfo, "MaxLumaPixelsHEVC");
    if (!maxLumaPixelsHEVC.isEmpty()) {
        this->maxLumaPixelsHEVC = maxLumaPixelsHEVC.toInt();
    }
    else {
        this->maxLumaPixelsHEVC = 0;
    }

    this->displayModes = NvHTTP::getDisplayModeList(serverInfo);
    std::stable_sort(this->displayModes.begin(), this->displayModes.end(),
                     [](const NvDisplayMode& mode1, const NvDisplayMode& mode2) {
        return (uint64_t)mode1.width * mode1.height * mode1.refreshRate <
                (uint64_t)mode2.width * mode2.height * mode2.refreshRate;
    });

    // We can get an IPv4 loopback address if we're using the GS IPv6 Forwarder
    this->localAddress = NvAddress(NvHTTP::getXmlString(serverInfo, "LocalIP"), http.httpPort());
    // Hosts report their request's local socket address here. VPN/WAN polls
    // must never replace a previously discovered RFC1918 LAN address.
    if (!privateV4(QHostAddress(this->localAddress.address()))) {
        this->localAddress = NvAddress();
    }

    QString httpsPort = NvHTTP::getXmlString(serverInfo, "HttpsPort");
    if (httpsPort.isEmpty() || (this->activeHttpsPort = httpsPort.toUShort()) == 0) {
        this->activeHttpsPort = DEFAULT_HTTPS_PORT;
    }

    // This is an extension which is not present in GFE. It is present for Sunshine to be able
    // to support dynamic HTTP WAN ports without requiring the user to manually enter the port.
    QString remotePortStr = NvHTTP::getXmlString(serverInfo, "ExternalPort");
    if (remotePortStr.isEmpty() || (this->externalPort = remotePortStr.toUShort()) == 0) {
        this->externalPort = http.httpPort();
    }

    advertisedRemoteAddress = NvAddress(NvHTTP::getXmlString(serverInfo, "ExternalIP"), this->externalPort);
    // An advertised IP (often shared NAT) is only a candidate until queried and
    // its UUID checked. Never persist a different machine's forwarding address.
    if (!advertisedRemoteAddress.isNull() && advertisedRemoteAddress == http.address())
        remoteAddress = advertisedRemoteAddress;

    // Real Nvidia host software (GeForce Experience and RTX Experience) both use the 'Mjolnir'
    // codename in the state field and no version of Sunshine does. We can use this to bypass
    // some assumptions about Nvidia hardware that don't apply to Sunshine hosts.
    this->isNvidiaServerSoftware = NvHTTP::getXmlString(serverInfo, "state").contains("MJOLNIR");

    this->isPortaHost = NvHTTP::getXmlString(serverInfo, "PortaHost") == QStringLiteral("1");

    this->pairState = NvHTTP::getXmlString(serverInfo, "PairStatus") == "1" ?
                PS_PAIRED : PS_NOT_PAIRED;
    this->currentGameId = NvHTTP::getCurrentGame(serverInfo);
    this->appVersion = NvHTTP::getXmlString(serverInfo, "appversion");
    this->gfeVersion = NvHTTP::getXmlString(serverInfo, "GfeVersion");
    this->gpuModel = NvHTTP::getXmlString(serverInfo, "gputype");
    this->activeAddress = http.address();
    this->state = NvComputer::CS_ONLINE;
    this->pendingQuit = false;
    this->isSupportedServerVersion = CompatFetcher::isGfeVersionSupported(this->gfeVersion);
}

bool NvComputer::wake() const
{
    QByteArray wolPayload;

    {
        QReadLocker readLocker(&lock);

        if (state == NvComputer::CS_ONLINE) {
            qWarning() << name << "is already online";
            return true;
        }

        if (macAddress.isEmpty()) {
            qWarning() << name << "has no MAC address stored";
            return false;
        }

        // Create the WoL payload
        wolPayload.append(QByteArray::fromHex("FFFFFFFFFFFF"));
        for (int i = 0; i < 16; i++) {
            wolPayload.append(macAddress);
        }
        Q_ASSERT(wolPayload.size() == 102);
    }

    // Ports used as-is
    const quint16 STATIC_WOL_PORTS[] = {
        9, // Standard WOL port (privileged port)
        47009, // Port opened by Moonlight Internet Hosting Tool for WoL (non-privileged port)
    };

    // Ports offset by the HTTP base port for hosts using alternate ports
    const quint16 DYNAMIC_WOL_PORTS[] = {
        47998, 47999, 48000, 48002, 48010, // Ports opened by GFE
    };

    // Add the addresses that we know this host to be
    // and broadcast addresses for this link just in
    // case the host has timed out in ARP entries.
    QMap<QString, quint16> addressMap;
    QSet<quint16> basePortSet;
    const auto uniqueHostAddresses = uniqueAddresses();
    for (const NvAddress& addr : uniqueHostAddresses) {
        addressMap.insert(addr.address(), addr.port());
        basePortSet.insert(addr.port());
    }
    addressMap.insert("255.255.255.255", 0);

    // Try to broadcast on all available NICs
    const auto allInterfaces = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface& nic : allInterfaces) {
        // Ensure the interface is up and skip the loopback adapter
        if ((nic.flags() & QNetworkInterface::IsUp) == 0 ||
                (nic.flags() & QNetworkInterface::IsLoopBack) != 0) {
            continue;
        }

        QHostAddress allNodesMulticast("FF02::1");
        const auto allInterfaceAddresses = nic.addressEntries();
        for (const QNetworkAddressEntry& addr : allInterfaceAddresses) {
            // Store the scope ID for this NIC if IPv6 is enabled
            if (!addr.ip().scopeId().isEmpty()) {
                allNodesMulticast.setScopeId(addr.ip().scopeId());
            }

            // Skip IPv6 which doesn't support broadcast
            if (!addr.broadcast().isNull()) {
                addressMap.insert(addr.broadcast().toString(), 0);
            }
        }

        if (!allNodesMulticast.scopeId().isEmpty()) {
            addressMap.insert(allNodesMulticast.toString(), 0);
        }
    }

    // Try all unique address strings or host names
    bool success = false;
    for (auto i = addressMap.constBegin(); i != addressMap.constEnd(); i++) {
        QHostAddress literalAddress;
        QList<QHostAddress> addressList;

        // If this is an IPv4/IPv6 literal, don't use QHostInfo::fromName() because that will
        // try to perform a reverse DNS lookup that leads to delays sending WoL packets.
        if (literalAddress.setAddress(i.key())) {
            addressList.append(literalAddress);
        }
        else {
            QHostInfo hostInfo = QHostInfo::fromName(i.key());
            if (hostInfo.error() != QHostInfo::NoError) {
                qWarning() << "Error resolving" << i.key() << ":" << hostInfo.errorString();
                continue;
            }

            addressList.append(hostInfo.addresses());
        }

        // Try all IP addresses that this string resolves to
        for (QHostAddress& address : addressList) {
            QUdpSocket sock;

            // Send to all static ports
            for (quint16 port : STATIC_WOL_PORTS) {
                if (sock.writeDatagram(wolPayload, address, port)) {
                    qInfo().nospace().noquote() << "Sent WoL packet to " << name << " via " << address.toString() << ":" << port;
                    success = true;
                }
                else {
                    qWarning() << "Send failed:" << sock.error();
                }
            }

            QList<quint16> basePorts;
            if (i.value() != 0) {
                // If we have a known base port for this address, use only that port
                basePorts.append(i.value());
            }
            else {
                // If this is a broadcast address without a known HTTP port, try all of them
                basePorts.append(basePortSet.values());
            }

            // Send to all dynamic ports using the HTTP port offset(s) for this address
            for (quint16 basePort : basePorts) {
                for (quint16 port : DYNAMIC_WOL_PORTS) {
                    port = (port - 47989) + basePort;

                    if (sock.writeDatagram(wolPayload, address, port)) {
                        qInfo().nospace().noquote() << "Sent WoL packet to " << name << " via " << address.toString() << ":" << port;
                        success = true;
                    }
                    else {
                        qWarning() << "Send failed:" << sock.error();
                    }
                }
            }
        }
    }

    return success;
}

NvComputer::ReachabilityType NvComputer::getActiveAddressReachability() const
{
    NvAddress copyOfActiveAddress;

    {
        QReadLocker readLocker(&lock);

        if (activeAddress.isNull()) {
            return ReachabilityType::RI_UNKNOWN;
        }

        // Grab a copy of the active address to avoid having to hold
        // the computer lock while doing socket operations
        copyOfActiveAddress = activeAddress;
    }

    QTcpSocket s;
    s.setProxy(QNetworkProxy::NoProxy);
    s.connectToHost(copyOfActiveAddress.address(), copyOfActiveAddress.port());
    if (s.waitForConnected(3000)) {
        Q_ASSERT(!s.localAddress().isNull());
        Q_ASSERT(!s.peerAddress().isNull());

        const auto allInterfaces = QNetworkInterface::allInterfaces();
        for (const QNetworkInterface& nic : allInterfaces) {
            // Ensure the interface is up
            if ((nic.flags() & QNetworkInterface::IsUp) == 0) {
                continue;
            }

            const auto allInterfaceAddresses = nic.addressEntries();
            for (const QNetworkAddressEntry& addr : allInterfaceAddresses) {
                if (addr.ip() == s.localAddress()) {
                    qInfo() << "Found matching interface:" << nic.humanReadableName() << nic.hardwareAddress() << nic.flags();

#if QT_VERSION >= QT_VERSION_CHECK(5, 11, 0)
                    qInfo() << "Interface Type:" << nic.type();
                    qInfo() << "Interface MTU:" << nic.maximumTransmissionUnit();

                    if (nic.type() == QNetworkInterface::Virtual ||
                            nic.type() == QNetworkInterface::Ppp) {
                        // Treat PPP and virtual interfaces as likely VPNs
                        return ReachabilityType::RI_VPN;
                    }

                    if (nic.maximumTransmissionUnit() != 0 && nic.maximumTransmissionUnit() < 1500) {
                        // Treat MTUs under 1500 as likely VPNs
                        return ReachabilityType::RI_VPN;
                    }
#endif

                    if (nic.flags() & QNetworkInterface::IsPointToPoint) {
                        // Treat point-to-point links as likely VPNs.
                        // This check detects OpenVPN on Unix-like OSes.
                        return ReachabilityType::RI_VPN;
                    }

#ifdef Q_OS_WINDOWS
                    if (nic.name().startsWith("iftype53_") || nic.name().startsWith("iftype131_")) {
                        // Match by NDIS interface type. These values are Microsoft's recommended values for VPN connections:
                        // https://learn.microsoft.com/en-US/troubleshoot/windows-client/networking/windows-connection-manager-disconnects-wlan#more-information
                        //
                        // The following VPNs use IF_TYPE_PROP_VIRTUAL under Windows:
                        //  - WireguardNT VPNs
                        //  - All WinTun-based VPNs (such as Slack Nebula)
                        //  - OpenVPN with tap-windows6
                        return ReachabilityType::RI_VPN;
                    }
#endif

                    if (nic.hardwareAddress().startsWith("00:FF", Qt::CaseInsensitive)) {
                        // OpenVPN TAP interfaces have a MAC address starting with 00:FF on Windows
                        return ReachabilityType::RI_VPN;
                    }

                    if (nic.humanReadableName().startsWith("ZeroTier")) {
                        // ZeroTier interfaces always start with "ZeroTier"
                        return ReachabilityType::RI_VPN;
                    }

                    if (nic.humanReadableName().contains("VPN")) {
                        // This one is just a final VPN heuristic if all else fails
                        return ReachabilityType::RI_VPN;
                    }

                    // Didn't meet any of our VPN heuristics. Let's see if the peer address is on-link.
                    Q_ASSERT(addr.prefixLength() >= 0);
                    if (addr.prefixLength() >= 0 && s.localAddress().isInSubnet(s.peerAddress(), addr.prefixLength())) {
                        return ReachabilityType::RI_LAN;
                    }

                    // Default to unknown if nothing else matched
                    return ReachabilityType::RI_UNKNOWN;
                }
            }
        }

        qWarning() << "No match found for address:" << s.localAddress();
        return ReachabilityType::RI_UNKNOWN;
    }
    else {
        // If we fail to connect, just pretend that it's not a VPN
        qWarning() << "Unable to check for reachability within 3 seconds";
        return ReachabilityType::RI_UNKNOWN;
    }
}

bool NvComputer::updateAppList(QVector<NvApp> newAppList) {
    if (appList == newAppList) {
        return false;
    }

    // Propagate client-side attributes to the new app list
    for (const NvApp& existingApp : std::as_const(appList)) {
        for (NvApp& newApp : newAppList) {
            if (existingApp.id == newApp.id) {
                newApp.hidden = existingApp.hidden;
                newApp.directLaunch = existingApp.directLaunch;
            }
        }
    }

    appList = newAppList;
    sortAppList();
    return true;
}

QVector<NvAddress> NvComputer::uniqueAddresses() const
{
    QReadLocker readLocker(&lock);
    QVector<NvAddress> uniqueAddressList;

    // Start with addresses correctly ordered
    uniqueAddressList.append(localAddress);
    uniqueAddressList.append(activeAddress);
    uniqueAddressList.append(remoteAddress);
    uniqueAddressList.append(ipv6Address);
    uniqueAddressList.append(manualAddress);
    uniqueAddressList.append(advertisedRemoteAddress);
    std::stable_sort(uniqueAddressList.begin(), uniqueAddressList.end(), [](const NvAddress& a, const NvAddress& b) {
        return physicalLan(a) && !physicalLan(b);
    });

    // Prune duplicates (always giving precedence to the first)
    for (int i = 0; i < uniqueAddressList.count(); i++) {
        if (uniqueAddressList[i].isNull() || rejectedAddresses.contains(uniqueAddressList[i])) {
            uniqueAddressList.remove(i);
            i--;
            continue;
        }
        for (int j = i + 1; j < uniqueAddressList.count(); j++) {
            if (uniqueAddressList[i] == uniqueAddressList[j]) {
                // Always remove the later occurrence
                uniqueAddressList.remove(j);
                j--;
            }
        }
    }

    return uniqueAddressList;
}

bool NvComputer::update(const NvComputer& that)
{
    bool changed = false;

    // Lock us for write and them for read
    QWriteLocker thisLock(&this->lock);
    QReadLocker thatLock(&that.lock);

    // Also enforce this in release builds, including add/refresh races.
    if (this->uuid != that.uuid) return false;

    // A successful explicit add/mDNS refresh proves ownership of its contacted
    // endpoint again. Do not rehabilitate any merely advertised addresses.
    if (!that.activeAddress.isNull() && rejectedAddresses.removeAll(that.activeAddress)) {
        if (lastProbedRemoteAddress == that.activeAddress) lastProbedRemoteAddress = NvAddress();
        changed = true;
    }

#define ASSIGN_IF_CHANGED(field)       \
    if (this->field != that.field) {   \
        this->field = that.field;      \
        changed = true;                \
    }

#define ASSIGN_IF_CHANGED_AND_NONEMPTY(field) \
    if (!that.field.isEmpty() &&              \
        this->field != that.field) {          \
        this->field = that.field;             \
        changed = true;                       \
    }

#define ASSIGN_IF_CHANGED_AND_NONNULL(field)  \
    if (!that.field.isNull() &&               \
        this->field != that.field) {          \
        this->field = that.field;             \
        changed = true;                       \
    }

    if (!hasCustomName) {
        // Only overwrite the name if it's not custom
        ASSIGN_IF_CHANGED(name);
    }
    ASSIGN_IF_CHANGED_AND_NONEMPTY(macAddress);
    ASSIGN_IF_CHANGED_AND_NONNULL(localAddress);
    // Clear obsolete STUN-derived endpoints and changed advertisements. A
    // validated endpoint can survive polls through another interface only while
    // the host continues advertising it.
    if (!that.remoteAddress.isNull() || remoteAddress != that.advertisedRemoteAddress) {
        ASSIGN_IF_CHANGED(remoteAddress);
    }
    ASSIGN_IF_CHANGED(advertisedRemoteAddress);
    ASSIGN_IF_CHANGED_AND_NONNULL(ipv6Address);
    ASSIGN_IF_CHANGED_AND_NONNULL(manualAddress);
    ASSIGN_IF_CHANGED(activeHttpsPort);
    ASSIGN_IF_CHANGED(externalPort);
    ASSIGN_IF_CHANGED(pairState);
    ASSIGN_IF_CHANGED(serverCodecModeSupport);
    ASSIGN_IF_CHANGED(currentGameId);
    ASSIGN_IF_CHANGED(activeAddress);
    ASSIGN_IF_CHANGED(state);
    ASSIGN_IF_CHANGED(gfeVersion);
    ASSIGN_IF_CHANGED(appVersion);
    ASSIGN_IF_CHANGED(isSupportedServerVersion);
    ASSIGN_IF_CHANGED(isNvidiaServerSoftware);
    ASSIGN_IF_CHANGED(isPortaHost);
    ASSIGN_IF_CHANGED(maxLumaPixelsHEVC);
    ASSIGN_IF_CHANGED(gpuModel);
    ASSIGN_IF_CHANGED_AND_NONNULL(serverCert);
    ASSIGN_IF_CHANGED_AND_NONEMPTY(displayModes);

    if (!that.appList.isEmpty()) {
        // updateAppList() handles merging client-side attributes
        updateAppList(that.appList);
    }

    return changed;
}
