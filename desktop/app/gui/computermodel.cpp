#include "computermodel.h"

#include <QThreadPool>
#include <QTimer>
#include <QHostAddress>

#include "settings/streamingpreferences.h"

namespace {
// Seconds a wake request may take before the row reverts (design: 90 s).
constexpr int kWakeTimeoutMs = 90 * 1000;

bool isTailscale(const QString& host)
{
    const QHostAddress address(host);
    const QString name = host.endsWith('.') ? host.chopped(1) : host;
    return address.isInSubnet(QHostAddress("100.64.0.0"), 10) ||
           address.isInSubnet(QHostAddress("fd7a:115c:a1e0::"), 48) ||
           name.endsWith(".ts.net", Qt::CaseInsensitive);
}

int routeFor(const NvComputer* computer)
{
    if (computer->state != NvComputer::CS_ONLINE || computer->activeAddress.isNull()) {
        return ComputerModel::RouteUnknown;
    }

    const QHostAddress address(computer->activeAddress.address());
    if (isTailscale(computer->activeAddress.address())) {
        return ComputerModel::RouteTailscale;
    }
    if (computer->activeAddress == computer->localAddress ||
            address.isInSubnet(QHostAddress("10.0.0.0"), 8) ||
            address.isInSubnet(QHostAddress("172.16.0.0"), 12) ||
            address.isInSubnet(QHostAddress("192.168.0.0"), 16) ||
            address.isLinkLocal() || address.isUniqueLocalUnicast() || address.isLoopback()) {
        return ComputerModel::RouteLan;
    }
    return ComputerModel::RouteInternet;
}

bool isLocalAddress(const NvAddress& address)
{
    const QHostAddress host(address.address());
    return host.isInSubnet(QHostAddress("10.0.0.0"), 8) ||
           host.isInSubnet(QHostAddress("172.16.0.0"), 12) ||
           host.isInSubnet(QHostAddress("192.168.0.0"), 16) ||
           host.isLinkLocal() || host.isUniqueLocalUnicast() || host.isLoopback();
}

QString addressText(const NvAddress& address)
{
    if (address.isNull()) {
        return QString();
    }
    const bool tailscale = isTailscale(address.address());
    return tailscale ? QObject::tr("%1 (Tailscale)").arg(address.address()) : address.address();
}
}

ComputerModel::ComputerModel(QObject* object)
    : QAbstractListModel(object) {}

void ComputerModel::initialize(ComputerManager* computerManager)
{
    m_ComputerManager = computerManager;
    connect(m_ComputerManager, &ComputerManager::computerStateChanged,
            this, &ComputerModel::handleComputerStateChanged);
    connect(m_ComputerManager, &ComputerManager::pairingCompleted,
            this, &ComputerModel::handlePairingCompleted);

    m_Computers = m_ComputerManager->getComputers();

    connect(m_ComputerManager, &ComputerManager::pairingResult,
            this, &ComputerModel::handlePairingResult);
    refreshLastUsed();
}

int ComputerModel::indexOfUuid(QString uuid)
{
    for (int i = 0; i < m_Computers.count(); i++) {
        QReadLocker lock(&m_Computers[i]->lock);
        if (m_Computers[i]->uuid == uuid) {
            return i;
        }
    }
    return -1;
}

void ComputerModel::refreshLastUsed()
{
    m_LastUsed.clear();
    for (NvComputer* computer : std::as_const(m_Computers)) {
        QString uuid;
        {
            QReadLocker lock(&computer->lock);
            uuid = computer->uuid;
        }
        m_LastUsed.insert(uuid, StreamingPreferences::hostLastUsed(uuid));
    }
    if (!m_Computers.isEmpty()) {
        emit dataChanged(createIndex(0, 0), createIndex(m_Computers.count() - 1, 0), {LastUsedRole});
    }
}

void ComputerModel::setWaking(const QString& uuid, bool waking)
{
    if (waking) {
        // A new generation invalidates the timeout of an earlier request.
        const quint64 generation = ++m_NextWakeGeneration;
        m_WakeGeneration.insert(uuid, generation);
        QTimer::singleShot(kWakeTimeoutMs, this, [this, uuid, generation]() {
            if (m_WakeGeneration.value(uuid, 0) != generation) {
                return;
            }
            const int index = indexOfUuid(uuid);
            m_WakeGeneration.remove(uuid);
            if (index >= 0) {
                QString name;
                {
                    QReadLocker lock(&m_Computers[index]->lock);
                    name = m_Computers[index]->name;
                }
                emit dataChanged(createIndex(index, 0), createIndex(index, 0));
                emit wakeTimedOut(name);
            }
        });
    }
    else {
        m_WakeGeneration.remove(uuid);
    }

    const int index = indexOfUuid(uuid);
    if (index >= 0) {
        emit dataChanged(createIndex(index, 0), createIndex(index, 0));
    }
}

QVariant ComputerModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid()) {
        return QVariant();
    }

    Q_ASSERT(index.row() >= 0 && index.row() < m_Computers.count());

    NvComputer* computer = m_Computers[index.row()];
    QReadLocker lock(&computer->lock);

    switch (role) {
    case NameRole:
        return computer->name;
    case OnlineRole:
        return computer->state == NvComputer::CS_ONLINE;
    case PairedRole:
        return computer->pairState == NvComputer::PS_PAIRED;
    case BusyRole:
        return computer->currentGameId != 0;
    case WakeableRole:
        return !computer->macAddress.isEmpty();
    case StatusUnknownRole:
        return computer->state == NvComputer::CS_UNKNOWN;
    case ServerSupportedRole:
        return computer->isSupportedServerVersion;
    case UuidRole:
        return computer->uuid;
    case RouteRole:
        return routeFor(computer);
    case LastUsedRole:
        return m_LastUsed.value(computer->uuid, 0);
    case WakingRole:
        return computer->state != NvComputer::CS_ONLINE && m_WakeGeneration.contains(computer->uuid);
    case RunningAppNameRole:
        if (computer->state == NvComputer::CS_ONLINE && computer->currentGameId != 0) {
            for (const NvApp& app : computer->appList) {
                if (app.id == computer->currentGameId) {
                    return app.name;
                }
            }
        }
        return QString();
    case DetailsMapRole: {
        QVariantMap details;
        details["online"] = computer->state == NvComputer::CS_ONLINE;
        details["route"] = routeFor(computer);
        // A manually added address counts as local when it is on this network.
        const bool manualIsLocal = !computer->manualAddress.isNull() && isLocalAddress(computer->manualAddress);
        details["localAddress"] = addressText(!computer->localAddress.isNull() ? computer->localAddress
                                              : (manualIsLocal ? computer->manualAddress : NvAddress()));
        details["remoteAddress"] = addressText(!computer->remoteAddress.isNull() ? computer->remoteAddress
                                               : (manualIsLocal ? NvAddress() : computer->manualAddress));
        details["mac"] = computer->macAddress.isEmpty() ? QString() : QString(computer->macAddress.toHex(':')).toUpper();
        details["paired"] = computer->pairState == NvComputer::PS_PAIRED;
        details["server"] = computer->isPortaHost ? QStringLiteral("Porta") : tr("Compatible host");
        return details;
    }
    case DetailsRole: {
        QString state, pairState;

        switch (computer->state) {
        case NvComputer::CS_ONLINE:
            state = tr("Online");
            break;
        case NvComputer::CS_OFFLINE:
            state = tr("Offline");
            break;
        default:
            state = tr("Unknown");
            break;
        }

        switch (computer->pairState) {
        case NvComputer::PS_PAIRED:
            pairState = tr("Paired");
            break;
        case NvComputer::PS_NOT_PAIRED:
            pairState = tr("Unpaired");
            break;
        default:
            pairState = tr("Unknown");
            break;
        }

        return tr("Name: %1").arg(computer->name) + '\n' +
               tr("Status: %1").arg(state) + '\n' +
               tr("Active Address: %1").arg(computer->activeAddress.toString()) + '\n' +
               tr("UUID: %1").arg(computer->uuid) + '\n' +
               tr("Local Address: %1").arg(computer->localAddress.toString()) + '\n' +
               tr("Remote Address: %1").arg(computer->remoteAddress.toString()) + '\n' +
               tr("IPv6 Address: %1").arg(computer->ipv6Address.toString()) + '\n' +
               tr("Manual Address: %1").arg(computer->manualAddress.toString()) + '\n' +
               tr("MAC Address: %1").arg(computer->macAddress.isEmpty() ? tr("Unknown") : QString(computer->macAddress.toHex(':'))) + '\n' +
               tr("Pair State: %1").arg(pairState) + '\n' +
               tr("Running Game ID: %1").arg(computer->state == NvComputer::CS_ONLINE ? QString::number(computer->currentGameId) : tr("Unknown")) + '\n' +
               tr("HTTPS Port: %1").arg(computer->state == NvComputer::CS_ONLINE ? QString::number(computer->activeHttpsPort) : tr("Unknown"));
    }
    default:
        return QVariant();
    }
}

int ComputerModel::rowCount(const QModelIndex& parent) const
{
    // We should not return a count for valid index values,
    // only the parent (which will not have a "valid" index).
    if (parent.isValid()) {
        return 0;
    }

    return m_Computers.count();
}

QHash<int, QByteArray> ComputerModel::roleNames() const
{
    QHash<int, QByteArray> names;

    names[NameRole] = "name";
    names[OnlineRole] = "online";
    names[PairedRole] = "paired";
    names[BusyRole] = "busy";
    names[WakeableRole] = "wakeable";
    names[StatusUnknownRole] = "statusUnknown";
    names[ServerSupportedRole] = "serverSupported";
    names[DetailsRole] = "details";
    names[UuidRole] = "uuid";
    names[RouteRole] = "route";
    names[LastUsedRole] = "lastUsed";
    names[WakingRole] = "waking";
    names[DetailsMapRole] = "detailsMap";
    names[RunningAppNameRole] = "runningAppName";

    return names;
}

Session* ComputerModel::createSessionForCurrentGame(int computerIndex)
{
    Q_ASSERT(computerIndex >= 0 && computerIndex < m_Computers.count());

    NvComputer* computer = m_Computers[computerIndex];

    // We must currently be streaming a game to use this function
    Q_ASSERT(computer->currentGameId != 0);

    for (NvApp& app : computer->appList) {
        if (app.id == computer->currentGameId) {
            return new Session(computer, app);
        }
    }

    // We have a current running app but it's not in our app list
    Q_ASSERT(false);
    return nullptr;
}

void ComputerModel::deleteComputer(int computerIndex)
{
    Q_ASSERT(computerIndex >= 0 && computerIndex < m_Computers.count());

    beginRemoveRows(QModelIndex(), computerIndex, computerIndex);

    // m_Computer[computerIndex] will be deleted by this call
    m_ComputerManager->deleteHost(m_Computers[computerIndex]);

    // Remove the now invalid item
    m_Computers.removeAt(computerIndex);

    endRemoveRows();
}

class DeferredWakeHostTask : public QRunnable
{
public:
    DeferredWakeHostTask(NvComputer* computer)
        : m_Computer(computer) {}

    void run()
    {
        m_Computer->wake();
    }

private:
    NvComputer* m_Computer;
};

void ComputerModel::wakeComputer(int computerIndex)
{
    Q_ASSERT(computerIndex >= 0 && computerIndex < m_Computers.count());

    DeferredWakeHostTask* wakeTask = new DeferredWakeHostTask(m_Computers[computerIndex]);
    QThreadPool::globalInstance()->start(wakeTask);

    QString uuid;
    {
        QReadLocker lock(&m_Computers[computerIndex]->lock);
        uuid = m_Computers[computerIndex]->uuid;
    }
    setWaking(uuid, true);
}

void ComputerModel::renameComputer(int computerIndex, QString name)
{
    Q_ASSERT(computerIndex >= 0 && computerIndex < m_Computers.count());

    m_ComputerManager->renameHost(m_Computers[computerIndex], name);
}

QString ComputerModel::generatePinString()
{
    return m_ComputerManager->generatePinString();
}

class DeferredTestConnectionTask : public QObject, public QRunnable
{
    Q_OBJECT
public:
    void run()
    {
        unsigned int portTestResult = LiTestClientConnectivity("qt.conntest.moonlight-stream.org", 443, ML_PORT_FLAG_ALL);
        if (portTestResult == ML_TEST_RESULT_INCONCLUSIVE) {
            emit connectionTestCompleted(-1, QString());
        }
        else {
            char blockedPorts[512];
            LiStringifyPortFlags(portTestResult, "\n", blockedPorts, sizeof(blockedPorts));
            emit connectionTestCompleted(portTestResult, QString(blockedPorts));
        }
    }

signals:
    void connectionTestCompleted(int result, QString blockedPorts);
};

void ComputerModel::quitRunningApp(QString uuid)
{
    const int index = indexOfUuid(uuid);
    if (index >= 0) m_ComputerManager->quitRunningApp(m_Computers[index]);
}

void ComputerModel::testConnectionForComputer(int)
{
    DeferredTestConnectionTask* testConnectionTask = new DeferredTestConnectionTask();
    QObject::connect(testConnectionTask, &DeferredTestConnectionTask::connectionTestCompleted,
                     this, &ComputerModel::connectionTestCompleted);
    QThreadPool::globalInstance()->start(testConnectionTask);
}

void ComputerModel::pairComputer(int computerIndex, QString pin)
{
    Q_ASSERT(computerIndex >= 0 && computerIndex < m_Computers.count());

    m_ComputerManager->pairHost(m_Computers[computerIndex], pin);
}

void ComputerModel::cancelPairing(QString uuid)
{
    m_ComputerManager->cancelPairing(uuid);
}

void ComputerModel::handlePairingCompleted(NvComputer*, QString error)
{
    emit pairingCompleted(error.isEmpty() ? QVariant() : error);
}

void ComputerModel::handlePairingResult(NvComputer* computer, int result)
{
    QString uuid;
    {
        QReadLocker lock(&computer->lock);
        uuid = computer->uuid;
    }
    emit pairingResult(uuid, result);
}

void ComputerModel::handleComputerStateChanged(NvComputer* computer)
{
    {
        // A host that came online is no longer waking.
        QReadLocker lock(&computer->lock);
        if (computer->state == NvComputer::CS_ONLINE && m_WakeGeneration.contains(computer->uuid)) {
            m_WakeGeneration.remove(computer->uuid);
        }
    }

    QVector<NvComputer*> newComputerList = m_ComputerManager->getComputers();

    // Reset the model if the structural layout of the list has changed
    if (m_Computers != newComputerList) {
        beginResetModel();
        m_Computers = newComputerList;
        endResetModel();
        refreshLastUsed();
    }
    else {
        // Let the view know that this specific computer changed
        int index = m_Computers.indexOf(computer);
        if (index >= 0) emit dataChanged(createIndex(index, 0), createIndex(index, 0));
    }
}

#include "computermodel.moc"
