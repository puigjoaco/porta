#pragma once

#include <QObject>
#include <QHostAddress>
#include <QJsonObject>
#include <QLockFile>
#include <memory>

// Addresses, rather than display names, identify this machine. A peer may have
// the same hostname, and an mDNS responder may rename our instance on collision.
bool isLocalComputer(const QStringList& candidates, const QList<QHostAddress>& localAddresses);
bool isLocalComputer(const QStringList& candidates);

class OutgoingRoleLease
{
public:
    static std::unique_ptr<OutgoingRoleLease> acquire(QString* error);
    static QString lockPath();
    static bool active();
private:
    OutgoingRoleLease();
    QLockFile m_Lock;
};

class LocalRoleGuard : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    // Missing/malformed/unsupported host status is unknown, never falsely busy.
    static QJsonObject hostStatus();
    static bool hostBusy(const QJsonObject& status);
    Q_INVOKABLE QVariantMap query() const;
};
