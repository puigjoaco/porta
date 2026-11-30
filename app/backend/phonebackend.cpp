#include "phonebackend.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTcpSocket>

namespace PhoneBackend {
QVector<Device> parseDevices(const QByteArray& output)
{
    QVector<Device> devices;
    const QRegularExpression whitespace(QStringLiteral("\\s+"));
    for (const QString& line : QString::fromUtf8(output).split('\n')) {
        const auto tokens = line.trimmed().split(whitespace, Qt::SkipEmptyParts);
        if (tokens.size() < 2 || tokens[0] == "List" || tokens[0].startsWith('*')) continue;
        if (tokens[1] != "device" && tokens[1] != "unauthorized" && tokens[1] != "offline") continue;
        Device device{tokens[0], QString(), tokens[1], QStringLiteral("usb")};
        for (int i = 2; i < tokens.size(); ++i) {
            if (tokens[i].startsWith("model:")) device.model = tokens[i].mid(6).replace('_', ' ');
        }
        if (device.model.isEmpty()) device.model = QStringLiteral("Android device");
        if (device.serial.contains("._adb-tls-connect._tcp")) device.transport = QStringLiteral("wireless");
        else if (device.serial.startsWith("emulator-")) device.transport = QStringLiteral("emulator");
        else if (device.serial.contains(':')) device.transport = QStringLiteral("wireless");
        devices.append(device);
    }
    return devices;
}

QJsonArray devicesJson(const QVector<Device>& devices)
{
    QJsonArray result;
    for (const auto& device : devices) {
        result.append(QJsonObject{{"serial", device.serial}, {"name", device.model}, {"state", device.state},
                                  {"transport", device.transport}, {"available", device.state == "device" && device.transport != "emulator"}});
    }
    return result;
}

QString resolveAdb(const QString& configured, const QProcessEnvironment& environment,
                   const QString& home, QString* error)
{
    error->clear();
    const QString override = environment.value("PORTA_ADB").trimmed();
    QString selection = override.isEmpty() ? configured.trimmed() : override;
    if (selection.isEmpty()) selection = environment.value("ADB").trimmed();
    const auto paths = environment.value("PATH").split(QDir::listSeparator(), Qt::SkipEmptyParts);
    auto executable = [&paths](QString name) {
        if (QDir::isAbsolutePath(name)) {
            const QFileInfo info(name);
            return info.isFile() && info.isExecutable() ? info.absoluteFilePath() : QString();
        }
        // QStandardPaths treats an empty list as the real PATH, which would
        // defeat explicit environment resolution (and tests).
        return paths.isEmpty() ? QString() : QStandardPaths::findExecutable(name, paths);
    };
    if (!selection.isEmpty()) {
        const QString path = executable(selection.startsWith("~/") ? home + selection.mid(1) : selection);
        if (path.isEmpty()) *error = QStringLiteral("Configured adb is not executable: %1").arg(selection);
        return path;
    }
    QString path = executable(QStringLiteral("adb"));
    if (path.isEmpty()) path = executable(home + QStringLiteral("/Android/Sdk/platform-tools/adb"));
    if (path.isEmpty()) *error = QStringLiteral("adb was not found. Set PhoneManager.adbPath or PORTA_ADB to Android SDK platform-tools/adb.");
    return path;
}

QStringList scrcpyArguments(const Device& device)
{
    // H.264 hardware encoding is widely available; AV1 is software-only on
    // some current phones. No display queue or automatic power-state changes.
    return {"--serial=" + device.serial, "--window-title=Porta — " + device.model,
            "--video-codec=h264", "--max-size=1280", "--video-bit-rate=8M", "--max-fps=60",
            "--video-buffer=0", "--no-audio", "--keyboard=sdk", "--mouse=sdk",
            "--no-mipmaps", "--no-power-on", "--no-clipboard-autosync",
            "--shortcut-mod=lalt,lsuper", "--print-fps"};
}

QString commandLine(const QString& program, const QStringList& arguments, const QString& adb)
{
    auto quote = [](QString value) { return "'" + value.replace("'", "'\\''") + "'"; };
    QString result = "ADB=" + quote(adb) + " " + quote(program);
    for (const auto& argument : arguments) result += " " + quote(argument);
    return result;
}

bool checkAdbServer(const QString& adb, const QProcessEnvironment& environment, QString* error)
{
    error->clear();
    // Custom/remote adb servers need their own protocol probe. Refuse instead
    // of accidentally checking one server and letting adb restart another.
    if ((!environment.value("ADB_SERVER_SOCKET").isEmpty() &&
         environment.value("ADB_SERVER_SOCKET") != "tcp:127.0.0.1:5037") ||
        (!environment.value("ANDROID_ADB_SERVER_ADDRESS").isEmpty() &&
         environment.value("ANDROID_ADB_SERVER_ADDRESS") != "127.0.0.1") ||
        (!environment.value("ANDROID_ADB_SERVER_PORT").isEmpty() &&
         environment.value("ANDROID_ADB_SERVER_PORT") != "5037")) {
        *error = QStringLiteral("Custom adb server endpoints are unsupported; Porta will not risk restarting a different adb server.");
        return false;
    }
    QProcess version;
    version.setProcessEnvironment(environment);
    version.start(adb, {"version"});
    if (!version.waitForFinished(2000) || version.exitStatus() != QProcess::NormalExit || version.exitCode() != 0) {
        version.kill(); version.waitForFinished(1000);
        *error = QStringLiteral("Unable to read the configured adb version.");
        return false;
    }
    const auto clientVersion = version.readAllStandardOutput();
    const auto match = QRegularExpression(QStringLiteral("Android Debug Bridge version 1\\.0\\.(\\d+)"))
                           .match(QString::fromUtf8(clientVersion));
    if (!match.hasMatch()) {
        *error = QStringLiteral("Unrecognized adb protocol version; refusing to contact the server.");
        return false;
    }
    QTcpSocket socket;
    socket.connectToHost(QHostAddress::LocalHost, 5037);
    if (!socket.waitForConnected(500)) {
        // Only a refused connection is proof there is no running server.
        if (socket.error() == QAbstractSocket::ConnectionRefusedError) return true;
        *error = QStringLiteral("Cannot safely inspect the running adb server.");
        return false;
    }
    socket.write("000chost:version");
    socket.flush();
    QByteArray reply;
    while (reply.size() < 12 && socket.waitForReadyRead(500)) reply += socket.readAll();
    return compatibleAdbProtocol(clientVersion, reply, error);
}

bool compatibleAdbProtocol(const QByteArray& clientVersion, const QByteArray& reply, QString* error)
{
    error->clear();
    const auto match = QRegularExpression(QStringLiteral("Android Debug Bridge version 1\\.0\\.(\\d+)"))
                           .match(QString::fromUtf8(clientVersion));
    bool lengthOk = false, protocolOk = false;
    const int length = reply.mid(4, 4).toInt(&lengthOk, 16);
    const int protocol = reply.mid(8, 4).toInt(&protocolOk, 16);
    if (!match.hasMatch() || reply.size() != 12 || !reply.startsWith("OKAY") || !lengthOk || length != 4 || !protocolOk) {
        *error = QStringLiteral("Cannot safely identify the running adb server protocol.");
        return false;
    }
    if (protocol != match.captured(1).toInt()) {
        *error = QStringLiteral("The configured adb and running server have different protocol versions. Select the adb used by the running server; Porta will not restart it.");
        return false;
    }
    return true;
}

Discovery discover(const QString& configured, const std::shared_ptr<std::atomic_bool>& cancelled)
{
    Discovery result;
    const auto environment = QProcessEnvironment::systemEnvironment();
    result.adb = resolveAdb(configured, environment, QDir::homePath(), &result.error);
    if (result.adb.isEmpty() || !checkAdbServer(result.adb, environment, &result.error)) return result;
    QProcess process;
    process.setProcessEnvironment(environment);
    process.start(result.adb, {"devices", "-l"});
    // Discovery is background work, not a reason to retain a closed client.
    // Short waits let shutdown cancel even a wedged adb process.
    QElapsedTimer elapsed;
    elapsed.start();
    while (process.state() != QProcess::NotRunning && elapsed.elapsed() < 5000 &&
           !(cancelled && cancelled->load())) {
        process.waitForFinished(50);
    }
    if (process.state() != QProcess::NotRunning) {
        process.kill(); process.waitForFinished(1000);
        result.error = QStringLiteral("adb device discovery timed out.");
    }
    else if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        result.error = QStringLiteral("adb device discovery failed: %1").arg(QString::fromUtf8(process.readAllStandardError()).trimmed());
    }
    else result.devices = parseDevices(process.readAllStandardOutput());
    return result;
}
}
