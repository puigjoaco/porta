#pragma once

#include "phonebackend.h"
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
    QString activeSerial() const { return m_ActiveSerial; }
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void startDiscovery();
    Q_INVOKABLE void stopDiscovery();
    Q_INVOKABLE QString previewCommand(const QString& serial) const;
    Q_INVOKABLE bool open(const QString& serial);
    Q_INVOKABLE void close();
signals:
    void adbPathChanged();
    void devicesChanged();
    void discoveringChanged();
    void errorChanged();
    void activeChanged();
    void streamFinished(int exitCode);
    void logMessage(QString message);
private:
    void setError(const QString& error);
    const PhoneBackend::Device* find(const QString& serial) const;
    PhoneBackend::Discovery m_Discovery;
    QString m_Error;
    QString m_ActiveSerial;
    QFutureWatcher<PhoneBackend::Discovery> m_Watcher;
    QTimer m_Timer;
    bool m_RefreshPending = false;
    QProcess m_Process;
    std::unique_ptr<OutgoingRoleLease> m_Role;
};
