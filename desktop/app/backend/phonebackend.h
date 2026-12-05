#pragma once

#include <QJsonArray>
#include <QHash>
#include <QHostAddress>
#include <QProcessEnvironment>
#include <QStringList>
#include <QVector>
#include <atomic>
#include <memory>

namespace PhoneBackend {
struct Device {
    QString serial;
    QString model;
    QString state;
    QString transport;
    // Physical serial when known; never infer identity from a model name.
    QString identity;
    QString transportId = {};
};

struct WirelessService {
    QString name;
    QStringList endpoints;
};
QString wirelessSerial(QString name);
QString wirelessEndpoint(const QHostAddress& address, quint16 port);
QVector<Device> deduplicateDevices(const QVector<Device>& devices, const QVector<WirelessService>& services,
                                   const QString& activeSerial = {});
class ConnectPolicy {
public:
    ConnectPolicy();
    // Enroll only after adb lists an authorized wireless transport. A confirmed
    // endpoint replaces older endpoints for this physical serial.
    void remember(const QString& serial, const QStringList& endpoints);
    void connectionFailed(const QString& endpoint, qint64 now);
    QVector<WirelessService> rememberedServices() const;
    void syncConnectedEndpoints(const QVector<Device>& devices);
    QString cachedIdentity(const QString& endpoint, qint64 now) const;
    void cacheIdentity(const QString& endpoint, const QString& serial, const QString& transportId, qint64 now);
    bool shouldIdentify(const QString& endpoint, qint64 now);
    // One endpoint per phone, at most two attempts per pass, 30s per endpoint.
    // now is UTC milliseconds, so persisted cooldowns survive restarts.
    QStringList candidates(const QVector<WirelessService>& services, const QVector<Device>& devices, qint64 now);
private:
    struct Endpoint {
        QString serial, address;
        qint64 attempted = -1, failedSince = -1;
    };
    struct CachedIdentity {
        QString serial;
        QString transportId;
        qint64 verifiedAt = -1;
    };
    void save() const;
    QVector<Endpoint> m_Remembered;
    QHash<QString, qint64> m_Attempts, m_IdentityAttempts;
    QHash<QString, CachedIdentity> m_CachedIdentities;
};

QVector<Device> parseDevices(const QByteArray& output);
QJsonArray devicesJson(const QVector<Device>& devices);
// An explicitly configured executable must work; never silently select another adb.
QString resolveAdb(const QString& configured, const QProcessEnvironment& environment,
                   const QString& home, QString* error);
QStringList scrcpyArguments(const Device& device);
QString commandLine(const QString& program, const QStringList& arguments, const QString& adb);
// Read the existing adb server's protocol using its socket, BEFORE any adb command
// that might restart it. adb version itself does not contact the server.
bool checkAdbServer(const QString& adb, const QProcessEnvironment& environment, QString* error);
bool compatibleAdbProtocol(const QByteArray& clientVersion, const QByteArray& serverReply, QString* error);
struct Discovery {
    QVector<Device> devices;
    QString adb;
    QString error;
};
Discovery discover(const QString& configured, const std::shared_ptr<std::atomic_bool>& cancelled = {},
                   const QVector<WirelessService>& services = {}, const std::shared_ptr<ConnectPolicy>& policy = {},
                   const QString& activeSerial = {});
}
