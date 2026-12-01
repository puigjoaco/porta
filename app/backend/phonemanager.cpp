#include "phonemanager.h"

#include <QSettings>
#include <QCoreApplication>
#include <QDir>
#include <QStandardPaths>
#include <QtConcurrent/QtConcurrentRun>

PhoneManager::PhoneManager(QObject* parent) : QAbstractListModel(parent)
{
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
        m_Stopping->store(true);
        m_RefreshPending = false;
        stopDiscovery();
        close();
    });
    m_OpenDeadline.setSingleShot(true);
    m_CloseDeadline.setSingleShot(true);
    connect(&m_OpenDeadline, &QTimer::timeout, this, [this] {
        const auto serial = m_PendingSerial;
        m_PendingSerial.clear();
        setError(tr("The phone launch timed out."));
        close();
        if (!serial.isEmpty()) emit openFinished(serial, false);
    });
    connect(&m_CloseDeadline, &QTimer::timeout, &m_Process, &QProcess::kill);
    connect(&m_Process, &QProcess::started, this, [this] {
        if (m_PendingSerial.isEmpty()) { m_Process.kill(); return; }
        m_OpenDeadline.stop();
        const auto serial = m_PendingSerial;
        m_PendingSerial.clear();
        emit openFinished(serial, true);
    });
    connect(&m_LaunchWatcher, &QFutureWatcher<LaunchPreparation>::finished, this, [this] {
        auto result = m_LaunchWatcher.future().takeResult(); // Move the lease out of the future's storage.
        if (m_PendingSerial.isEmpty()) return; // Cancelled/expired preflight cannot launch later.
        const auto serial = m_PendingSerial;
        const auto device = find(serial);
        if (!result.error.isEmpty() || !device || device->state != "device") {
            m_OpenDeadline.stop();
            m_PendingSerial.clear();
            setError(result.error.isEmpty() ? tr("This phone is unavailable.") : result.error);
            emit openFinished(serial, false);
            return;
        }
        m_Role = std::move(result.role);
        m_Process.setProcessEnvironment(result.environment);
        m_ActiveSerial = serial;
        emit activeChanged();
        m_Process.start(QStandardPaths::findExecutable("scrcpy"), PhoneBackend::scrcpyArguments(*device));
    });
    m_Timer.setInterval(3000);
    connect(&m_Timer, &QTimer::timeout, this, &PhoneManager::refresh);
    connect(&m_Mdns, &PhoneMdns::servicesChanged, this, &PhoneManager::refresh);
    connect(&m_Watcher, &QFutureWatcher<PhoneBackend::Discovery>::finished, this, [this] {
        if (m_DiscoveryCancelled->load()) {
            emit discoveringChanged();
            if (m_RefreshPending) { m_RefreshPending = false; refresh(); }
            return;
        }
        auto next = m_Watcher.result();
        // Keep a device that disappeared during this run selectable, so its
        // permission/reconnection instructions remain available.
        for (auto previous : std::as_const(m_Discovery.devices)) {
            bool found = false;
            for (const auto& current : std::as_const(next.devices)) found |= previous.serial == current.serial;
            if (!found) { previous.state = "missing"; next.devices.append(previous); }
        }
        next.devices = PhoneBackend::deduplicateDevices(next.devices, m_Mdns.services(), m_ActiveSerial);
        beginResetModel();
        m_Discovery = std::move(next);
        endResetModel();
        setError(m_StreamError.isEmpty() ? m_Discovery.error : m_StreamError);
        emit devicesChanged();
        emit discoveringChanged();
        if (m_RefreshPending) { m_RefreshPending = false; refresh(); }
    });
    m_Process.setProcessChannelMode(QProcess::MergedChannels);
    connect(&m_Process, &QProcess::readyReadStandardOutput, this, [this] {
        const auto output = m_Process.readAllStandardOutput();
        m_RecentOutput = (m_RecentOutput + output).right(8192);
        emit logMessage(QString::fromUtf8(output));
    });
    connect(&m_Process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        setError(tr("scrcpy failed: %1").arg(m_Process.errorString()));
        if (error == QProcess::FailedToStart) {
            m_OpenDeadline.stop();
            const auto serial = m_PendingSerial;
            m_PendingSerial.clear();
            m_Role.reset();
            m_ActiveSerial.clear();
            emit activeChanged();
            if (!serial.isEmpty()) emit openFinished(serial, false);
            emit closeFinished();
        }
    });
    connect(&m_Process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this](int code, QProcess::ExitStatus status) {
        m_CloseDeadline.stop();
        if (!m_Closing && (code != 0 || status != QProcess::NormalExit)) {
            m_ErrorSerial = m_ActiveSerial;
            if (m_RecentOutput.contains("INJECT_EVENTS") || m_RecentOutput.contains("SecurityException"))
                m_StreamError = tr("On the phone, enable USB debugging (Security settings), then reconnect.");
            else {
                QString cause;
                for (const auto& line : QString::fromUtf8(m_RecentOutput).split('\n'))
                    if (line.contains("ERROR", Qt::CaseInsensitive)) cause = line.trimmed();
                m_StreamError = cause.isEmpty() ? tr("The phone window closed with exit code %1.").arg(code) : cause.right(512);
            }
            setError(m_StreamError);
        }
        m_Role.reset();
        m_Closing = false;
        m_ActiveSerial.clear();
        emit activeChanged();
        emit streamFinished(code);
        emit closeFinished();
    });
}

PhoneManager::~PhoneManager()
{
    stopDiscovery();
    m_Stopping->store(true);
    close();
    m_Watcher.waitForFinished();
    m_LaunchWatcher.waitForFinished();
    if (m_Process.state() != QProcess::NotRunning) { m_Process.kill(); m_Process.waitForFinished(1000); }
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
    if (m_Stopping->load()) return;
    if (m_Watcher.isRunning()) { m_RefreshPending = true; return; }
    const auto configured = adbPath();
    m_DiscoveryCancelled = std::make_shared<std::atomic_bool>(false);
    m_Watcher.setFuture(QtConcurrent::run([configured, cancelled = m_DiscoveryCancelled,
                                         services = m_Mdns.services(), policy = m_ConnectPolicy,
                                         activeSerial = m_ActiveSerial] {
        return PhoneBackend::discover(configured, cancelled, services, policy, activeSerial);
    }));
    emit discoveringChanged();
}

void PhoneManager::check(const QString& serial)
{
    if (m_ErrorSerial == serial) { m_ErrorSerial.clear(); m_StreamError.clear(); setError({}); }
    refresh();
}

void PhoneManager::startDiscovery()
{
    if (m_Stopping->load()) return;
    m_Mdns.start();
    m_Timer.start();
    refresh();
}

void PhoneManager::stopDiscovery()
{
    m_Timer.stop();
    m_Mdns.stop();
    m_RefreshPending = false;
    if (m_DiscoveryCancelled) m_DiscoveryCancelled->store(true);
}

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
    if (m_LaunchWatcher.isRunning() || !m_PendingSerial.isEmpty() || m_Process.state() != QProcess::NotRunning) { setError(tr("A phone stream is already running.")); return false; }
    const auto device = find(serial);
    if (!device || device->state != "device" || device->transport == "emulator" || !m_Discovery.error.isEmpty()) {
        setError(tr("This phone is unavailable. Refresh devices and authorize USB or wireless debugging on the phone.")); return false;
    }
    const auto program = QStandardPaths::findExecutable("scrcpy");
    if (program.isEmpty()) { setError(tr("scrcpy is not installed. Install scrcpy 3.3 or later to control Android devices.")); return false; }
    m_ErrorSerial.clear(); m_StreamError.clear(); m_RecentOutput.clear();
    setError({});
    m_Closing = false;
    m_PendingSerial = serial;
    m_OpenDeadline.start(7000);
    const auto configured = adbPath();
    m_LaunchWatcher.setFuture(QtConcurrent::run([configured] {
        LaunchPreparation result;
        result.environment = QProcessEnvironment::systemEnvironment();
        result.adb = PhoneBackend::resolveAdb(configured, result.environment, QDir::homePath(), &result.error);
        if (result.adb.isEmpty() || !PhoneBackend::checkAdbServer(result.adb, result.environment, &result.error)) return result;
        result.role = OutgoingRoleLease::acquire(&result.error);
        result.environment.insert("ADB", result.adb);
        return result;
    }));
    return true;
}

void PhoneManager::close()
{
    m_OpenDeadline.stop();
    const auto pending = m_PendingSerial;
    m_PendingSerial.clear();
    if (!pending.isEmpty()) emit openFinished(pending, false);
    if (m_Process.state() == QProcess::NotRunning) { emit closeFinished(); return; }
    m_Closing = true;
    m_Process.terminate();
    m_CloseDeadline.start(2000);
}
