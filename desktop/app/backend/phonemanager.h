#pragma once

#include "phonebackend.h"
#include "phonemdns.h"
#include "localroleguard.h"

#include <QAbstractListModel>
#include <QFutureWatcher>
#include <QProcess>
#include <QTimer>

class PhoneManager : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(QString adbPath READ adbPath WRITE setAdbPath NOTIFY adbPathChanged)
    Q_PROPERTY(QString effectiveAdbPath READ effectiveAdbPath NOTIFY devicesChanged)
    Q_PROPERTY(bool discovering READ discovering NOTIFY discoveringChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY errorChanged)
    Q_PROPERTY(QString errorSerial READ errorSerial NOTIFY errorChanged)
    Q_PROPERTY(QString activeSerial READ activeSerial NOTIFY activeChanged)
public:
    explicit PhoneManager(QObject* parent = nullptr);
    ~PhoneManager() override;
    enum Role { SerialRole = Qt::UserRole + 1, NameRole, StateRole, TransportRole, AvailableRole };
    Q_ENUM(Role)
    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    QString adbPath() const;
    void setAdbPath(const QString& path);
    QString effectiveAdbPath() const { return m_Discovery.adb; }
    bool discovering() const { return m_Watcher.isRunning(); }
    QString lastError() const { return m_Error; }
    QString errorSerial() const { return m_ErrorSerial; }
    QString activeSerial() const { return m_ActiveSerial; }
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void check(const QString& serial);
    Q_INVOKABLE void startDiscovery();
    Q_INVOKABLE void stopDiscovery();
    Q_INVOKABLE QString previewCommand(const QString& serial) const;
    Q_INVOKABLE bool open(const QString& serial);
    Q_INVOKABLE void close();
signals:
    void openFinished(QString serial, bool success);
    void closeFinished();
    void adbPathChanged();
    void devicesChanged();
    void discoveringChanged();
    void errorChanged();
    void activeChanged();
    void streamFinished(int exitCode);
    void logMessage(QString message);
private:
    struct LaunchPreparation {
        QString adb, error;
        QProcessEnvironment environment;
        std::shared_ptr<OutgoingRoleLease> role;
    };
    void setError(const QString& error);
    const PhoneBackend::Device* find(const QString& serial) const;
    PhoneBackend::Discovery m_Discovery;
    QString m_Error;
    QString m_ErrorSerial, m_StreamError;
    QByteArray m_RecentOutput;
    QString m_ActiveSerial;
    QFutureWatcher<PhoneBackend::Discovery> m_Watcher;
    QFutureWatcher<LaunchPreparation> m_LaunchWatcher;
    QString m_PendingSerial;
    QTimer m_OpenDeadline, m_CloseDeadline;
    bool m_Closing = false;
    QTimer m_Timer;
    PhoneMdns m_Mdns;
    std::shared_ptr<std::atomic_bool> m_DiscoveryCancelled;
    // Accessed only by the single discovery worker, never by the UI thread.
    std::shared_ptr<PhoneBackend::ConnectPolicy> m_ConnectPolicy = std::make_shared<PhoneBackend::ConnectPolicy>();
    bool m_RefreshPending = false;
    std::shared_ptr<std::atomic_bool> m_Stopping = std::make_shared<std::atomic_bool>(false);
    QProcess m_Process;
    std::shared_ptr<OutgoingRoleLease> m_Role;
};
