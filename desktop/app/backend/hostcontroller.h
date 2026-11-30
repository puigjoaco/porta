#pragma once
#include <QObject>
#include <QProcess>
#include <QTimer>
#include <QVariantMap>

// Desktop bridge for the public, own-user host controller. Never runs a shell.
class HostController : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap status READ status NOTIFY changed)
    Q_PROPERTY(bool enabled READ enabled NOTIFY changed)
    Q_PROPERTY(bool installed READ installed NOTIFY changed)
    Q_PROPERTY(bool incoming READ incoming NOTIFY changed)
    Q_PROPERTY(bool pending READ pending NOTIFY changed)
    Q_PROPERTY(QString controllerName READ controllerName NOTIFY changed)
    Q_PROPERTY(QString computerName READ computerName CONSTANT)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString errorCode READ errorCode NOTIFY changed)
    Q_PROPERTY(QVariantList pairings READ pairings NOTIFY changed)
    Q_PROPERTY(QVariantList linkedClients READ linkedClients NOTIFY changed)
    Q_PROPERTY(bool localControl READ localControl NOTIFY changed)
public:
    explicit HostController(QObject* parent = nullptr);
    ~HostController() override;
    QVariantMap status() const { return m_Status; }
    bool enabled() const { return m_Status.value("enabled").toBool(); }
    bool installed() const { return m_Status.value("installed").toBool(); }
    bool incoming() const;
    bool pending() const { return m_Action.state() != QProcess::NotRunning || m_Disconnect.state() != QProcess::NotRunning; }
    QString controllerName() const;
    QString computerName() const;
    QString error() const { return m_Error; }
    QString errorCode() const { return m_ErrorCode; }
    QVariantList pairings() const { return m_Status.value("pairings").toList(); }
    QVariantList linkedClients() const { return m_Status.value("linked_clients").toList(); }
    bool localControl() const { return m_Status.value("local_control").toBool(); }
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void setEnabled(bool enabled);
    Q_INVOKABLE void approvePairing(const QString& id, const QString& pin, const QString& name);
    Q_INVOKABLE void rejectPairing(const QString& id);
    Q_INVOKABLE void removeClient(const QString& id);
    Q_INVOKABLE void disconnectClient();
    Q_INVOKABLE void startMonitoring();
    Q_INVOKABLE void stopMonitoring();
signals:
    void changed();
    void actionFinished(QString action, bool success);
private:
    void runAction(const QStringList& arguments, const QByteArray& input = {});
    QString m_CurrentAction;
    QProcess m_Query, m_Action, m_Disconnect;
    QTimer m_Poll, m_QueryDeadline, m_ActionDeadline, m_DisconnectDeadline;
    QVariantMap m_Status;
    QString m_Error, m_ErrorCode;
};
