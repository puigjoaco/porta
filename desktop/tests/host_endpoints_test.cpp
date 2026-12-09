#include "../app/backend/nvcomputer.h"
#include <QtTest>
#include <QNetworkInterface>
#include <QTemporaryDir>
#include <QTimer>
#include <QElapsedTimer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QSslSocket>
#include <QSslKey>
#include <QProcess>
#include <QFile>
#include <cstring>

extern "C" const char* LiGetLaunchUrlQueryParameters() { return ""; }

static QByteArray info(const char* uuid, const char* local, const char* external = "")
{
    return QByteArray("<root status_code=\"200\"><hostname>fixture</hostname><uniqueid>") + uuid +
        "</uniqueid><LocalIP>" + local + "</LocalIP><ExternalIP>" + external +
        "</ExternalIP><state>SUNSHINE_SERVER_FREE</state><appversion>7.1.0.0</appversion></root>";
}

class Reply : public QNetworkReply
{
public:
    Reply(const QNetworkRequest& request, QByteArray body, QObject* parent) : QNetworkReply(parent), m_Body(body)
    {
        setRequest(request); setUrl(request.url()); open(QIODevice::ReadOnly);
        QTimer::singleShot(0, this, [this] { setFinished(true); emit readyRead(); emit finished(); });
    }
    void abort() override {}
    qint64 readData(char* destination, qint64 maximum) override
    {
        auto size = qMin(maximum, qint64(m_Body.size() - m_Offset));
        if (!size) return -1;
        std::memcpy(destination, m_Body.constData() + m_Offset, size);
        m_Offset += size;
        return size;
    }
private:
    QByteArray m_Body;
    qsizetype m_Offset = 0;
};
class Network : public QNetworkAccessManager
{
public:
    QHash<QString, QByteArray> replies;
    QStringList contacted;
    QNetworkReply* createRequest(Operation, const QNetworkRequest& request, QIODevice*) override
    {
        auto host = request.url().host(); contacted.append(host);
        return new Reply(request, replies.value(host), this);
    }
};

static void replyHttp(QTcpSocket* socket, const QByteArray& body)
{
    socket->readAll();
    socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " +
                  QByteArray::number(body.size()) + "\r\n\r\n" + body);
    socket->disconnectFromHost();
}

static void serveHttp(QTcpServer& server, const QByteArray& body, int* requests = nullptr)
{
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&server, body, requests] {
        while (server.hasPendingConnections()) {
            auto* socket = server.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, body, requests] {
                if (requests) ++*requests;
                replyHttp(socket, body);
            });
            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        }
    });
}

class TlsPeer : public QTcpServer
{
public:
    QSslCertificate certificate;
    QSslKey key;
    QByteArray body;
protected:
    void incomingConnection(qintptr descriptor) override
    {
        auto* socket = new QSslSocket(this);
        if (!socket->setSocketDescriptor(descriptor)) { delete socket; return; }
        socket->setLocalCertificate(certificate);
        socket->setPrivateKey(key);
        socket->setPeerVerifyMode(QSslSocket::VerifyNone);
        QObject::connect(socket, &QSslSocket::readyRead, socket, [this, socket] { replyHttp(socket, body); });
        QObject::connect(socket, &QSslSocket::disconnected, socket, &QObject::deleteLater);
        socket->startServerEncryption();
    }
};

// Keeps connections open (Content-Length, no close) and counts them.
class KeepAliveTlsPeer : public QTcpServer
{
public:
    QSslCertificate certificate;
    QSslKey key;
    QByteArray body;
    int connections = 0;
protected:
    void incomingConnection(qintptr descriptor) override
    {
        auto* socket = new QSslSocket(this);
        if (!socket->setSocketDescriptor(descriptor)) { delete socket; return; }
        ++connections;
        socket->setLocalCertificate(certificate);
        socket->setPrivateKey(key);
        socket->setPeerVerifyMode(QSslSocket::VerifyNone);
        QObject::connect(socket, &QSslSocket::readyRead, socket, [this, socket] {
            socket->readAll();
            socket->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
        });
        QObject::connect(socket, &QSslSocket::disconnected, socket, &QObject::deleteLater);
        socket->startServerEncryption();
    }
};

static bool makeCertificate(const QString& directory, const QString& name, QSslCertificate& certificate, QSslKey& key)
{
    const auto certPath = directory + "/" + name + "-cert.pem";
    const auto keyPath = directory + "/" + name + "-key.pem";
    QProcess openssl;
    openssl.start("openssl", {"req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                  "-subj", "/CN=" + name, "-keyout", keyPath, "-out", certPath});
    if (!openssl.waitForFinished(10000) || openssl.exitCode() != 0) return false;
    QFile certFile(certPath), keyFile(keyPath);
    if (!certFile.open(QIODevice::ReadOnly) || !keyFile.open(QIODevice::ReadOnly)) return false;
    certificate = QSslCertificate(certFile.readAll());
    key = QSslKey(keyFile.readAll(), QSsl::Rsa);
    return !certificate.isNull() && !key.isNull();
}

class EndpointsTest : public QObject
{
    Q_OBJECT
    QTemporaryDir directory;
private slots:
    void initTestCase()
    {
        QVERIFY(directory.isValid());
        QCoreApplication::setOrganizationName("PortaTests");
        QCoreApplication::setApplicationName("Endpoints");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory.path());
    }
    void vpnPreservesLanAndDropsClientStun()
    {
        QSettings settings;
        settings.setValue("uuid", "laptop");
        settings.setValue("localaddress", "192.168.7.172");
        settings.setValue("remoteaddress", "203.0.113.2");
        NvComputer host(settings);
        Network network;
        network.replies["100.64.10.2"] = info("laptop", "100.64.10.2");
        bool changed = false;
        QVERIFY(host.pollAddress(NvAddress("100.64.10.2", DEFAULT_HTTP_PORT), &network, changed));
        QCOMPARE(host.localAddress.address(), QString("192.168.7.172"));
        QVERIFY(host.remoteAddress.isNull());
        QCOMPARE(host.activeAddress.address(), QString("100.64.10.2"));
    }
    void wrongIdentityDoesNotOfflineReachableHost()
    {
        QSettings settings;
        settings.clear(); settings.setValue("uuid", "laptop");
        settings.setValue("remoteaddress", "203.0.113.2");
        settings.setValue("manualaddress", "100.64.10.2");
        NvComputer host(settings);
        Network network;
        network.replies["203.0.113.2"] = info("torre", "192.168.4.27");
        network.replies["100.64.10.2"] = info("laptop", "100.64.10.2");
        bool changed = false;
        QVERIFY(host.pollAddresses(&network, changed));
        QVERIFY(changed); QCOMPARE(host.state, NvComputer::CS_ONLINE);
        QCOMPARE(host.uuid, QString("laptop")); QVERIFY(host.remoteAddress.isNull());
        QCOMPARE(host.activeAddress.address(), QString("100.64.10.2"));
        QVERIFY(!host.uniqueAddresses().contains(NvAddress("203.0.113.2", DEFAULT_HTTP_PORT)));
        network.contacted.clear();
        QVERIFY(host.pollAddresses(&network, changed));
        QCOMPARE(network.contacted, QStringList{"100.64.10.2"});
        // A paired record must discard the wrong UUID before attempting TLS
        // with the other PC's certificate.
        host.remoteAddress = NvAddress("203.0.113.2", DEFAULT_HTTP_PORT);
        host.rejectedAddresses.clear();
        host.serverCert = IdentityManager::get()->getSslConfig().localCertificate();
        QVERIFY(!host.serverCert.isNull());
        network.contacted.clear();
        QVERIFY(!host.pollAddress(host.remoteAddress, &network, changed));
        QCOMPARE(network.contacted, QStringList{"203.0.113.2"});
        QVERIFY(host.remoteAddress.isNull());
    }
    void advertisedNatMustProveItsIdentity()
    {
        Network network;
        NvHTTP http(NvAddress("192.168.4.27", DEFAULT_HTTP_PORT), 0, {}, true, &network);
        NvComputer host(http, info("torre", "192.168.4.27", "203.0.113.2"));
        QVERIFY(host.remoteAddress.isNull());
        network.replies["203.0.113.2"] = info("torre", "192.168.4.27", "203.0.113.2");
        bool changed = false;
        QVERIFY(host.pollAddress(host.advertisedRemoteAddress, &network, changed));
        QCOMPARE(host.remoteAddress.address(), QString("203.0.113.2"));
        NvComputer wrong(http, info("laptop", "192.168.7.172"));
        QVERIFY(!host.update(wrong)); QCOMPARE(host.uuid, QString("torre"));
    }
    void probeAdvertisementPreservesLan()
    {
        Network network;
        NvHTTP http(NvAddress("192.168.4.27", DEFAULT_HTTP_PORT), 0, {}, true, &network);
        NvComputer host(http, info("torre", "192.168.4.27", "203.0.113.2"));
        network.replies["192.168.4.27"] = info("torre", "192.168.4.27", "203.0.113.2");
        network.replies["203.0.113.2"] = info("torre", "192.168.4.27", "203.0.113.2");
        bool changed = false;
        QVERIFY(host.pollAddresses(&network, changed));
        QCOMPARE(host.activeAddress.address(), QString("192.168.4.27"));
        QVERIFY(host.remoteAddress.isNull());
        QCOMPARE(network.contacted, QStringList{"192.168.4.27"});
        host.probeRemoteAddress(&network, changed);
        QCOMPARE(host.remoteAddress.address(), QString("203.0.113.2"));
        QCOMPARE(host.activeAddress.address(), QString("192.168.4.27"));
        QCOMPARE(network.contacted.size(), 2);
        network.contacted.clear();
        QVERIFY(host.pollAddresses(&network, changed));
        QCOMPARE(network.contacted.size(), 1);
        // A shared public IP forwarded to a different PC is rejected without
        // touching the healthy LAN connection or repeatedly polling the NAT.
        host.remoteAddress = {};
        host.lastProbedRemoteAddress = {};
        network.replies["203.0.113.2"] = info("laptop", "192.168.7.172");
        QVERIFY(host.pollAddresses(&network, changed));
        host.probeRemoteAddress(&network, changed);
        QCOMPARE(host.state, NvComputer::CS_ONLINE);
        QCOMPARE(host.activeAddress.address(), QString("192.168.4.27"));
        QVERIFY(host.remoteAddress.isNull());
        network.contacted.clear();
        QVERIFY(host.pollAddresses(&network, changed));
        QCOMPARE(network.contacted.size(), 1);
    }
    void pairedCandidateRequiresPinnedCertificate_data()
    {
        QTest::addColumn<bool>("revoked");
        QTest::newRow("paired") << false;
        QTest::newRow("host-revoked-client") << true;
    }
    void pairedCandidateRequiresPinnedCertificate()
    {
        QFETCH(bool, revoked);
        // Real TLS, with a disposable self-signed peer different from the pin.
        // Keys stay inside the test's private temporary directory, never logs.
        const auto certPath = directory.filePath("peer-cert.pem");
        const auto keyPath = directory.filePath("peer-key.pem");
        QProcess openssl;
        openssl.start("openssl", {"req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                      "-subj", "/CN=PortaEndpointTest", "-keyout", keyPath, "-out", certPath});
        QVERIFY(openssl.waitForFinished(10000));
        QCOMPARE(openssl.exitCode(), 0);
        QFile certFile(certPath), keyFile(keyPath);
        QVERIFY(certFile.open(QIODevice::ReadOnly) && keyFile.open(QIODevice::ReadOnly));
        TlsPeer tls;
        tls.certificate = QSslCertificate(certFile.readAll());
        tls.key = QSslKey(keyFile.readAll(), QSsl::Rsa);
        QVERIFY(!tls.certificate.isNull() && !tls.key.isNull());
        QVERIFY(tls.listen(QHostAddress::LocalHost));
        QTcpServer plain;
        QVERIFY(plain.listen(QHostAddress::LocalHost));
        auto body = info("torre", "192.168.4.27", "127.0.0.1");
        body.replace("</root>", "<HttpsPort>" + QByteArray::number(tls.serverPort()) + "</HttpsPort></root>");
        int plainRequests = 0;
        serveHttp(plain, body, &plainRequests);
        tls.body = body;
        QNetworkAccessManager network;
        NvHTTP initial(NvAddress("192.168.4.27", plain.serverPort()), 0, {}, true, &network);
        NvComputer host(initial, body);
        host.serverCert = IdentityManager::get()->getSslConfig().localCertificate();
        QVERIFY(!host.serverCert.isNull() && host.serverCert != tls.certificate);
        bool changed = false;
        host.probeRemoteAddress(&network, changed);
        QVERIFY(host.remoteAddress.isNull());
        QCOMPARE(plainRequests, 1); // No HTTP downgrade after the failed TLS pin.
        QCOMPARE(host.activeAddress.address(), QString("192.168.4.27"));
        QCOMPARE(host.state, NvComputer::CS_ONLINE);
        host.serverCert = tls.certificate;
        host.lastProbedRemoteAddress = {};
        if (revoked) tls.body = "<root status_code=\"401\" status_message=\"Client not authorized\"/>";
        host.probeRemoteAddress(&network, changed);
        const NvAddress candidate("127.0.0.1", plain.serverPort());
        QCOMPARE(host.remoteAddress, candidate);
        QCOMPARE(plainRequests, revoked ? 3 : 2); // Valid pinned XML 401 may fetch unpaired HTTP status.
        if (revoked) {
            host.pairState = NvComputer::PS_PAIRED;
            QVERIFY(host.pollAddress(candidate, &network, changed));
            QCOMPARE(host.state, NvComputer::CS_ONLINE);
            QCOMPARE(host.pairState, NvComputer::PS_NOT_PAIRED);
            QCOMPARE(host.uuid, QString("torre"));
            QCOMPARE(host.serverCert, tls.certificate);
            // Known-host manual rediscovery also uses the strict policy. It
            // must reach the pairing flow after authenticated client revocation.
            NvHTTP rediscovery(candidate, tls.serverPort(), tls.certificate, true, &network);
            NvComputer refreshed(rediscovery, rediscovery.getServerInfo(NvHTTP::NVLL_NONE, true, false));
            QCOMPARE(refreshed.state, NvComputer::CS_ONLINE);
            QCOMPARE(refreshed.pairState, NvComputer::PS_NOT_PAIRED);
            QCOMPARE(refreshed.uuid, host.uuid);
        }
    }
    void verifiedRefreshClearsRejection_data()
    {
        QTest::addColumn<bool>("mdns");
        QTest::newRow("manual-readd") << false;
        QTest::newRow("mdns-refresh") << true;
    }
    void verifiedRefreshClearsRejection()
    {
        QFETCH(bool, mdns);
        const NvAddress endpoint("192.168.4.27", DEFAULT_HTTP_PORT);
        Network network;
        NvHTTP http(endpoint, 0, {}, true, &network);
        NvComputer host(http, info("torre", "192.168.4.27"));
        host.manualAddress = endpoint;
        host.rejectAddress(endpoint);
        QVERIFY(!host.uniqueAddresses().contains(endpoint));
        NvComputer refreshed(http, info("torre", "192.168.4.27"));
        if (!mdns) refreshed.manualAddress = endpoint;
        QVERIFY(host.update(refreshed)); // PendingAddTask's verified refresh path.
        QVERIFY(!host.rejectedAddresses.contains(endpoint));
        QVERIFY(host.uniqueAddresses().contains(endpoint));
        network.replies[endpoint.address()] = info("torre", "192.168.4.27");
        bool changed = false;
        QVERIFY(host.pollAddresses(&network, changed));
        QCOMPARE(host.state, NvComputer::CS_ONLINE);
    }
    void foregroundPollDoesNotProbeSlowWan()
    {
        QTcpServer lan, wan;
        QVERIFY(lan.listen(QHostAddress::LocalHost) && wan.listen(QHostAddress::LocalHost));
        bool wanContacted = false;
        QObject::connect(&wan, &QTcpServer::newConnection, &wan, [&] {
            wanContacted = true;
            auto* socket = wan.nextPendingConnection(); socket->setParent(&wan);
        });
        auto body = info("torre", "192.168.4.27", "127.0.0.1");
        body.replace("</root>", "<ExternalPort>" + QByteArray::number(wan.serverPort()) + "</ExternalPort></root>");
        serveHttp(lan, body);
        QNetworkAccessManager network;
        const NvAddress endpoint("127.0.0.1", lan.serverPort());
        NvHTTP initial(endpoint, 0, {}, true, &network);
        NvComputer host(initial, body);
        host.localAddress = {}; // Keep the live loopback fixture first.
        host.manualAddress = endpoint;
        bool changed = false;
        QElapsedTimer elapsed; elapsed.start();
        QVERIFY(host.pollAddresses(&network, changed));
        QVERIFY(elapsed.elapsed() < 500);
        QVERIFY(!wanContacted);
        QCOMPARE(host.activeAddress, endpoint);
        QVERIFY(host.remoteAddress.isNull());
        bool stopped = false;
        QTimer::singleShot(50, &wan, [&] { stopped = true; });
        host.probeRemoteAddress(&network, changed, [&] { return stopped; });
        QVERIFY(wanContacted && stopped); // Background maintenance owns the slow request.
        QCOMPARE(host.state, NvComputer::CS_ONLINE);
        QCOMPARE(host.activeAddress, endpoint);
    }
    void realLoopbackPeers()
    {
        QTcpServer wrong, right;
        QVERIFY(wrong.listen(QHostAddress::LocalHost));
        QVERIFY(right.listen(QHostAddress::LocalHost));
        serveHttp(wrong, info("torre", "192.168.4.27"));
        serveHttp(right, info("laptop", "100.64.10.2"));
        QSettings settings; settings.clear(); settings.setValue("uuid", "laptop");
        settings.setValue("remoteaddress", "127.0.0.1"); settings.setValue("remoteport", wrong.serverPort());
        settings.setValue("manualaddress", "127.0.0.1"); settings.setValue("manualport", right.serverPort());
        NvComputer host(settings);
        QNetworkAccessManager network;
        bool changed = false;
        QVERIFY(host.pollAddresses(&network, changed));
        QCOMPARE(host.activeAddress.port(), right.serverPort());
        QCOMPARE(host.state, NvComputer::CS_ONLINE);
        QVERIFY(host.remoteAddress.isNull());
        host.serialize(settings, false);
        QVERIFY(settings.value("remoteaddress").toString().isEmpty());
        qInfo() << "Private TCP peer fallback and stale-address persistence passed; ports"
                << wrong.serverPort() << right.serverPort() << "closed at scope end";
    }
    void connectionRefreshCancelsInFlightRequest()
    {
        QTcpServer peer;
        QVERIFY(peer.listen(QHostAddress::LocalHost));
        QObject::connect(&peer, &QTcpServer::newConnection, &peer, [&] {
            auto* socket = peer.nextPendingConnection(); socket->setParent(&peer);
        });
        QSettings settings; settings.clear(); settings.setValue("uuid", "fixture");
        NvComputer host(settings);
        QNetworkAccessManager network;
        bool stopped = false, changed = false;
        QTimer::singleShot(50, &peer, [&] { stopped = true; });
        QElapsedTimer elapsed; elapsed.start();
        QVERIFY(!host.pollAddress(NvAddress("127.0.0.1", peer.serverPort()), &network, changed, [&] { return stopped; }));
        QVERIFY(stopped && elapsed.elapsed() < 500);
    }
    void lanPreferredAtConnectionRefresh()
    {
        QString lan;
        for (const auto& nic : QNetworkInterface::allInterfaces()) {
            if (!(nic.flags() & QNetworkInterface::IsUp) ||
                (nic.type() != QNetworkInterface::Ethernet && nic.type() != QNetworkInterface::Wifi)) continue;
            for (const auto& entry : nic.addressEntries())
                if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol) lan = entry.ip().toString();
        }
        if (lan.isEmpty()) QSKIP("No physical IPv4 interface");
        QSettings settings; settings.clear(); settings.setValue("uuid", "torre");
        settings.setValue("localaddress", lan);
        settings.setValue("manualaddress", "fixture.magicdns");
        NvComputer host(settings);
        host.activeAddress = NvAddress("100.64.10.1", DEFAULT_HTTP_PORT);
        Network network;
        network.replies[lan] = info("torre", lan.toUtf8().constData());
        bool changed = false;
        QVERIFY(host.pollAddresses(&network, changed));
        QCOMPARE(network.contacted, QStringList{lan});
        QCOMPARE(host.activeAddress.address(), lan);
    }
    void pairedHostPollsHttpsDirectlyAndUsesEtag304()
    {
        NvHTTP::clearEtagCache();
        const auto certPath = directory.filePath("direct-https-cert.pem");
        const auto keyPath = directory.filePath("direct-https-key.pem");
        QProcess openssl;
        openssl.start("openssl", {"req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                      "-subj", "/CN=PortaDirectHttpsTest", "-keyout", keyPath, "-out", certPath});
        QVERIFY(openssl.waitForFinished(10000));
        QCOMPARE(openssl.exitCode(), 0);
        QFile certFile(certPath), keyFile(keyPath);
        QVERIFY(certFile.open(QIODevice::ReadOnly) && keyFile.open(QIODevice::ReadOnly));

        TlsPeer tls;
        tls.certificate = QSslCertificate(certFile.readAll());
        tls.key = QSslKey(keyFile.readAll(), QSsl::Rsa);
        QVERIFY(!tls.certificate.isNull() && !tls.key.isNull());
        QVERIFY(tls.listen(QHostAddress::LocalHost));

        QTcpServer plain;
        QVERIFY(plain.listen(QHostAddress::LocalHost));
        int plainRequests = 0;
        auto body = info("torre", "192.168.4.27");
        body.replace("</root>", "<HttpsPort>" + QByteArray::number(tls.serverPort()) + "</HttpsPort><PairStatus>1</PairStatus></root>");
        serveHttp(plain, body, &plainRequests);
        tls.body = body;

        QNetworkAccessManager network;
        const NvAddress endpoint("127.0.0.1", plain.serverPort());
        NvHTTP initial(endpoint, 0, {}, true, &network);
        NvComputer host(initial, body);
        host.serverCert = tls.certificate;
        host.activeAddress = endpoint;
        host.activeHttpsPort = tls.serverPort();

        // An unknown/offline host starts with plain HTTP (identity + HTTPS port).
        host.state = NvComputer::CS_UNKNOWN;
        bool changed = false;
        QVERIFY(host.pollAddress(endpoint, &network, changed));
        QCOMPARE(plainRequests, 1);
        QCOMPARE(host.pairState, NvComputer::PS_PAIRED);

        // Once online, a paired host is polled over pinned HTTPS only.
        host.state = NvComputer::CS_ONLINE;
        changed = false;
        QVERIFY(host.pollAddress(endpoint, &network, changed));
        QVERIFY(host.pollAddress(endpoint, &network, changed));
        QCOMPARE(plainRequests, 1);
        QCOMPARE(host.pairState, NvComputer::PS_PAIRED);

        // Verify ETag / 304 caching over plain HTTP loopback server
        QTcpServer etagServer;
        QVERIFY(etagServer.listen(QHostAddress::LocalHost));
        int status200Count = 0;
        int status304Count = 0;
        const QByteArray etagBody = info("etag-host", "192.168.4.28");
        QObject::connect(&etagServer, &QTcpServer::newConnection, &etagServer, [&] {
            while (etagServer.hasPendingConnections()) {
                auto* socket = etagServer.nextPendingConnection();
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, etagBody, &status200Count, &status304Count] {
                    const QByteArray req = socket->readAll();
                    if (req.contains("If-None-Match: \"porta-etag-1\"")) {
                        ++status304Count;
                        socket->write("HTTP/1.1 304 Not Modified\r\nETag: \"porta-etag-1\"\r\nContent-Length: 0\r\n\r\n");
                    } else {
                        ++status200Count;
                        socket->write("HTTP/1.1 200 OK\r\nETag: \"porta-etag-1\"\r\nContent-Length: " +
                                      QByteArray::number(etagBody.size()) + "\r\n\r\n" + etagBody);
                    }
                    socket->flush();
                });
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });

        NvHTTP etagHttp(NvAddress("127.0.0.1", etagServer.serverPort()), 0, {}, true, &network);
        const QString first = etagHttp.getServerInfo(NvHTTP::NVLL_NONE, true);
        const QString second = etagHttp.getServerInfo(NvHTTP::NVLL_NONE, true);
        QCOMPARE(first, QString::fromUtf8(etagBody));
        QCOMPARE(second, QString::fromUtf8(etagBody));
        QCOMPARE(status200Count, 1);
        QCOMPARE(status304Count, 1);
        NvHTTP::clearEtagCache();
    }
    void keptAliveConnectionIsNeverReusedUnderAnotherPin()
    {
        KeepAliveTlsPeer tls;
        QSslCertificate other;
        QSslKey otherKey;
        QVERIFY(makeCertificate(directory.path(), "PinA", tls.certificate, tls.key));
        QVERIFY(makeCertificate(directory.path(), "PinB", other, otherKey));
        tls.body = info("torre", "192.168.4.27");
        QVERIFY(tls.listen(QHostAddress::LocalHost));

        QNetworkAccessManager network;
        const NvAddress endpoint("127.0.0.1", 1);
        NvHTTP first(endpoint, tls.serverPort(), tls.certificate, true, &network);
        QVERIFY(!first.getServerInfo(NvHTTP::NVLL_NONE, true, false).isEmpty());
        NvHTTP second(endpoint, tls.serverPort(), tls.certificate, true, &network);
        QVERIFY(!second.getServerInfo(NvHTTP::NVLL_NONE, true, false).isEmpty());
        QCOMPARE(tls.connections, 1); // Same pin: the connection is reused.

        // A different pin must handshake again and fail the pin check, never
        // ride the connection that was verified under the first pin.
        NvHTTP repinned(endpoint, tls.serverPort(), other, true, &network);
        bool rejected = false;
        try { repinned.getServerInfo(NvHTTP::NVLL_NONE, true, false); }
        catch (const GfeHttpResponseException& e) { rejected = e.getStatusCode() == 401; }
        QVERIFY(rejected);
        QCOMPARE(tls.connections, 2);
    }
    void pinnedHttpsFastFailureWithSameIdentityFailsThePoll()
    {
        // The host still answers HTTP with the expected identity and HTTPS
        // port, but its TLS certificate no longer matches the pin.
        TlsPeer tls;
        QSslCertificate pinned;
        QSslKey pinnedKey;
        QVERIFY(makeCertificate(directory.path(), "Served", tls.certificate, tls.key));
        QVERIFY(makeCertificate(directory.path(), "Pinned", pinned, pinnedKey));
        QVERIFY(tls.listen(QHostAddress::LocalHost));
        QTcpServer plain;
        QVERIFY(plain.listen(QHostAddress::LocalHost));
        int plainRequests = 0;
        auto body = info("torre", "192.168.4.27");
        body.replace("</root>", "<HttpsPort>" + QByteArray::number(tls.serverPort()) + "</HttpsPort></root>");
        serveHttp(plain, body, &plainRequests);
        tls.body = body;

        QNetworkAccessManager network;
        const NvAddress endpoint("127.0.0.1", plain.serverPort());
        NvHTTP initial(endpoint, 0, {}, true, &network);
        NvComputer host(initial, body);
        host.serverCert = pinned;
        host.activeAddress = endpoint;
        host.activeHttpsPort = tls.serverPort();
        host.state = NvComputer::CS_ONLINE;

        bool changed = false;
        QVERIFY(!host.pollAddress(endpoint, &network, changed)); // Fails cleanly, no terminate().
        QCOMPARE(plainRequests, 1);
    }
};
QTEST_GUILESS_MAIN(EndpointsTest)
#include "host_endpoints_test.moc"
