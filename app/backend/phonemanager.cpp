#include "phonemanager.h"

#include <QSettings>
#include <QDir>
#include <QStandardPaths>
#include <QtConcurrent/QtConcurrentRun>

PhoneManager::PhoneManager(QObject* parent) : QAbstractListModel(parent)
{
    m_Timer.setInterval(3000);
    connect(&m_Timer, &QTimer::timeout, this, &PhoneManager::refresh);
    connect(&m_Watcher, &QFutureWatcher<PhoneBackend::Discovery>::finished, this, [this] {
        beginResetModel();
        m_Discovery = m_Watcher.result();
        endResetModel();
        setError(m_Discovery.error);
        emit devicesChanged();
        emit discoveringChanged();
        if (m_RefreshPending) { m_RefreshPending = false; refresh(); }
    });
    m_Process.setProcessChannelMode(QProcess::MergedChannels);
    connect(&m_Process, &QProcess::readyReadStandardOutput, this, [this] {
        emit logMessage(QString::fromUtf8(m_Process.readAllStandardOutput()));
    });
    connect(&m_Process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        setError(tr("scrcpy failed: %1").arg(m_Process.errorString()));
        if (error == QProcess::FailedToStart) {
            m_Role.reset();
            m_ActiveSerial.clear();
            emit activeChanged();
        }
    });
    connect(&m_Process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this](int code, QProcess::ExitStatus status) {
        if (code != 0 || status != QProcess::NormalExit) setError(tr("scrcpy ended with exit code %1. See its log for details.").arg(code));
        m_Role.reset();
        m_ActiveSerial.clear();
        emit activeChanged();
        emit streamFinished(code);
    });
}

PhoneManager::~PhoneManager()
{
    stopDiscovery();
    close();
    m_Watcher.waitForFinished();
}

int PhoneManager::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : m_Discovery.devices.size();
}

QVariant PhoneManager::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_Discovery.devices.size()) return {};
    const auto& device = m_Discovery.devices[index.row()];
    switch (role) {
    case SerialRole: return device.serial;
    case NameRole: return device.model;
    case StateRole: return device.state;
    case TransportRole: return device.transport;
    case AvailableRole: return device.state == "device" && device.transport != "emulator";
    default: return {};
    }
}

QHash<int, QByteArray> PhoneManager::roleNames() const
{
    return {{SerialRole, "serial"}, {NameRole, "name"}, {StateRole, "state"},
            {TransportRole, "transport"}, {AvailableRole, "available"}};
}

QString PhoneManager::adbPath() const { return QSettings().value("phone/adbPath").toString(); }

void PhoneManager::setAdbPath(const QString& path)
{
    if (adbPath() == path) return;
    QSettings().setValue("phone/adbPath", path);
    emit adbPathChanged();
    refresh();
}

void PhoneManager::setError(const QString& error)
{
    if (m_Error == error) return;
    m_Error = error;
    emit errorChanged();
}

void PhoneManager::refresh()
{
    if (m_Watcher.isRunning()) { m_RefreshPending = true; return; }
    const auto configured = adbPath();
    m_Watcher.setFuture(QtConcurrent::run([configured] { return PhoneBackend::discover(configured); }));
    emit discoveringChanged();
}

void PhoneManager::startDiscovery() { m_Timer.start(); refresh(); }
void PhoneManager::stopDiscovery() { m_Timer.stop(); }

const PhoneBackend::Device* PhoneManager::find(const QString& serial) const
{
    for (const auto& device : m_Discovery.devices) if (device.serial == serial) return &device;
    return nullptr;
}

QString PhoneManager::previewCommand(const QString& serial) const
{
    const auto device = find(serial);
    if (!device || m_Discovery.adb.isEmpty()) return {};
    const auto program = QStandardPaths::findExecutable("scrcpy");
    return PhoneBackend::commandLine(program.isEmpty() ? QStringLiteral("scrcpy") : program,
                                     PhoneBackend::scrcpyArguments(*device), m_Discovery.adb);
}

bool PhoneManager::open(const QString& serial)
{
    if (m_Process.state() != QProcess::NotRunning) { setError(tr("A phone stream is already running.")); return false; }
    const auto device = find(serial);
    if (!device || device->state != "device" || device->transport == "emulator" || !m_Discovery.error.isEmpty()) {
        setError(tr("This phone is unavailable. Refresh devices and authorize USB or wireless debugging on the phone.")); return false;
    }
    const auto program = QStandardPaths::findExecutable("scrcpy");
    if (program.isEmpty()) { setError(tr("scrcpy is not installed. Install scrcpy 3.3 or later to control Android devices.")); return false; }
    QString error;
    auto environment = QProcessEnvironment::systemEnvironment();
    // Re-resolve configuration at launch, then verify before scrcpy can call adb.
    const auto adb = PhoneBackend::resolveAdb(adbPath(), environment, QDir::homePath(), &error);
    if (adb.isEmpty() || !PhoneBackend::checkAdbServer(adb, environment, &error)) { setError(error); return false; }
    m_Role = OutgoingRoleLease::acquire(&error);
    if (!m_Role) { setError(error); return false; }
    environment.insert("ADB", adb);
    m_Process.setProcessEnvironment(environment);
    setError({});
    m_ActiveSerial = serial;
    emit activeChanged();
    m_Process.start(program, PhoneBackend::scrcpyArguments(*device));
    return true;
}

void PhoneManager::close()
{
    if (m_Process.state() == QProcess::NotRunning) return;
    m_Process.terminate();
    if (!m_Process.waitForFinished(2000)) { m_Process.kill(); m_Process.waitForFinished(1000); }
}
