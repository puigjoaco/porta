#pragma once

#include <QJsonArray>
#include <QProcessEnvironment>
#include <QStringList>
#include <QVector>
#include <atomic>
#include <memory>

namespace PhoneBackend {
struct Device {
    QString serial;
    QString model;
    QString state;
    QString transport;
};

QVector<Device> parseDevices(const QByteArray& output);
QJsonArray devicesJson(const QVector<Device>& devices);
// An explicitly configured executable must work; never silently select another adb.
QString resolveAdb(const QString& configured, const QProcessEnvironment& environment,
                   const QString& home, QString* error);
QStringList scrcpyArguments(const Device& device);
QString commandLine(const QString& program, const QStringList& arguments, const QString& adb);
// Read the existing adb server's protocol using its socket, BEFORE any adb command
// that might restart it. adb version itself does not contact the server.
bool checkAdbServer(const QString& adb, const QProcessEnvironment& environment, QString* error);
bool compatibleAdbProtocol(const QByteArray& clientVersion, const QByteArray& serverReply, QString* error);
struct Discovery {
    QVector<Device> devices;
    QString adb;
    QString error;
};
Discovery discover(const QString& configured, const std::shared_ptr<std::atomic_bool>& cancelled = {});
}
