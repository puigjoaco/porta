#include "backend/computermanager.h"
#include "streaming/session.h"

#include <QAbstractListModel>
#include <QHash>

class ComputerModel : public QAbstractListModel
{
    Q_OBJECT

    enum Roles
    {
        NameRole = Qt::UserRole,
        OnlineRole,
        PairedRole,
        BusyRole,
        WakeableRole,
        StatusUnknownRole,
        ServerSupportedRole,
        DetailsRole,
        UuidRole,
        RouteRole,
        LastUsedRole,
        WakingRole,
        DetailsMapRole,
        RunningAppNameRole
    };

public:
    explicit ComputerModel(QObject* object = nullptr);

    // Must be called before any QAbstractListModel functions
    Q_INVOKABLE void initialize(ComputerManager* computerManager);

    QVariant data(const QModelIndex &index, int role) const override;

    int rowCount(const QModelIndex &parent) const override;

    virtual QHash<int, QByteArray> roleNames() const override;

    Q_INVOKABLE void deleteComputer(int computerIndex);

    Q_INVOKABLE QString generatePinString();

    Q_INVOKABLE void pairComputer(int computerIndex, QString pin);
    Q_INVOKABLE void cancelPairing(QString uuid);

    Q_INVOKABLE void quitRunningApp(QString uuid);

    Q_INVOKABLE void testConnectionForComputer(int computerIndex);

    Q_INVOKABLE void wakeComputer(int computerIndex);

    Q_INVOKABLE void renameComputer(int computerIndex, QString name);

    Q_INVOKABLE Session* createSessionForCurrentGame(int computerIndex);

    // Porta: row lookup by host UUID (-1 if the host is not in the list).
    Q_INVOKABLE int indexOfUuid(QString uuid);

    // Porta: re-reads per-host last-used times after a session.
    Q_INVOKABLE void refreshLastUsed();

    // Route labels used by the list (match RouteRole values).
    enum Route { RouteUnknown, RouteLan, RouteTailscale, RouteInternet };
    Q_ENUM(Route)

signals:
    void pairingCompleted(QVariant error);
    void connectionTestCompleted(int result, QString blockedPorts);

    // Porta: result codes are ComputerManager::PairingResult values.
    void pairingResult(QString uuid, int result);

    // Porta: a wake request did not bring the host online in time.
    void wakeTimedOut(QString name);

private slots:
    void handleComputerStateChanged(NvComputer* computer);

    void handlePairingCompleted(NvComputer* computer, QString error);

    void handlePairingResult(NvComputer* computer, int result);

private:
    void setWaking(const QString& uuid, bool waking);

    QVector<NvComputer*> m_Computers;
    ComputerManager* m_ComputerManager;
    QHash<QString, qint64> m_LastUsed;
    QHash<QString, quint64> m_WakeGeneration;
    quint64 m_NextWakeGeneration = 0;
};
