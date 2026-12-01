#include "localroleguard.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QNetworkInterface>
#include <QProcess>
#include <QStandardPaths>
#include <QVariantMap>
#ifdef Q_OS_LINUX
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

bool isLocalComputer(const QStringList& candidates, const QList<QHostAddress>& localAddresses)
{
    for (const auto& candidate : candidates) {
        // localhost is reserved. Do not compare arbitrary hostnames: two
        // machines called "desktop" must not suppress one another.
        if (candidate.compare("localhost", Qt::CaseInsensitive) == 0 ||
            candidate.compare("localhost.", Qt::CaseInsensitive) == 0) return true;
        QHostAddress address(candidate);
        if (address.isNull()) continue;
        if (address.isLoopback()) return true;
        for (const auto& local : localAddresses) {
            if (local.isNull() || local.isMulticast() || local == QHostAddress::Any ||
                local == QHostAddress::AnyIPv4 || local == QHostAddress::AnyIPv6) continue;
            // Scope must match for link-local IPv6; other addresses can be
            // reported with/without an interface scope by discovery providers.
            if (address.isLinkLocal() && address.protocol() == QAbstractSocket::IPv6Protocol &&
                address.scopeId() != local.scopeId()) continue;
            QHostAddress unscoped = address, localUnscoped = local;
            unscoped.setScopeId(QString());
            localUnscoped.setScopeId(QString());
            if (unscoped.isEqual(localUnscoped, QHostAddress::ConvertV4MappedToIPv4)) return true;
        }
    }
    return false;
}

bool isLocalComputer(const QStringList& candidates)
{
    return isLocalComputer(candidates, QNetworkInterface::allAddresses());
}

QString OutgoingRoleLease::lockPath()
{
    QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (runtime.isEmpty()) runtime = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    QDir().mkpath(runtime);
    return runtime + QStringLiteral("/porta-outgoing.lock");
}

OutgoingRoleLease::OutgoingRoleLease() : m_Lock(lockPath())
{
    // A stream may run for days; age alone must never invalidate its lock.
    m_Lock.setStaleLockTime(0);
}

std::unique_ptr<OutgoingRoleLease> OutgoingRoleLease::acquire(QString* error)
{
    error->clear();
    std::unique_ptr<OutgoingRoleLease> lease(new OutgoingRoleLease());
    if (!lease->m_Lock.tryLock()) {
        *error = QObject::tr("This computer already has an outgoing Porta stream, or its role lock cannot be acquired.");
        return nullptr;
    }
#ifdef Q_OS_LINUX
    // Hold our reservation while testing the host's reservation. The host does
    // the inverse, so concurrent admission can refuse both but cannot admit both.
    const QByteArray incoming = QFile::encodeName(QFileInfo(lockPath()).dir().filePath("porta-incoming.lock"));
    const int fd = ::open(incoming.constData(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) {
        *error = QObject::tr("The local Porta role lock cannot be checked.");
        return nullptr;
    }
    const bool busy = ::flock(fd, LOCK_EX | LOCK_NB) != 0;
    if (!busy) ::flock(fd, LOCK_UN);
    ::close(fd);
    if (busy) {
        *error = QObject::tr("This computer is being controlled by another device. End the incoming stream before connecting to another device.");
        return nullptr;
    }
#endif
    return lease;
}

bool OutgoingRoleLease::active()
{
    QLockFile lock(lockPath());
    lock.setStaleLockTime(0);
    return !lock.tryLock();
}

QJsonObject LocalRoleGuard::hostStatus()
{
    const QString program = QStandardPaths::findExecutable(QStringLiteral("porta-hostctl"));
    if (program.isEmpty()) return {};
    QProcess process;
    process.start(program, {"status", "--json"});
    if (!process.waitForFinished(1500)) {
        process.kill(); process.waitForFinished(500);
        return {};
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) return {};
    const auto document = QJsonDocument::fromJson(process.readAllStandardOutput());
    return document.isObject() ? document.object() : QJsonObject();
}

bool LocalRoleGuard::hostBusy(const QJsonObject& status)
{
    if (status.value("busy").isBool()) return status.value("busy").toBool();
    if (status.value("streaming").isBool()) return status.value("streaming").toBool();
    // A current client must be nonempty; enabled/active service alone is idle.
    const auto client = status.value("current_client");
    return (client.isString() && !client.toString().isEmpty()) ||
           (client.isObject() && !client.toObject().isEmpty());
}

QVariantMap LocalRoleGuard::query() const
{
    const auto host = hostStatus();
    const bool outgoing = OutgoingRoleLease::active();
    const bool incoming = hostBusy(host);
    const auto client = host.value("current_client");
    const bool known = host.value("busy").isBool() || host.value("streaming").isBool() ||
                       client.isString() || client.isObject() || client.isNull();
    return {{"outgoing_active", outgoing}, {"incoming_active", incoming},
            {"host_status_known", known}, {"can_start_outgoing", !outgoing && !incoming},
            {"outgoing_lock", OutgoingRoleLease::lockPath()}, {"host", host.toVariantMap()}};
}
