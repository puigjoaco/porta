#include "phone.h"
#include "backend/phonemanager.h"

#include <QCommandLineParser>
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>

int runRoleCommand(const QStringList& arguments)
{
    if (arguments.mid(1) != QStringList{"role", "status", "--json"}) {
        QTextStream(stderr) << "Usage: porta role status --json\n";
        return 2;
    }
    QTextStream(stdout) << QJsonDocument(QJsonObject::fromVariantMap(LocalRoleGuard().query())).toJson(QJsonDocument::Compact) << '\n';
    return 0;
}

int runPhoneCommand(const QStringList& arguments)
{
    QCommandLineParser parser;
    parser.setApplicationDescription("Discover and control Android devices with adb and scrcpy.\n"
                                     "porta phone list [--json]\nporta phone open <serial> [--dry-run]");
    parser.addHelpOption();
    parser.addOption({"json", "Print the device list as JSON."});
    parser.addOption({"dry-run", "Print the scrcpy command without opening a window."});
    parser.addPositionalArgument("phone", "Android device commands.");
    parser.addPositionalArgument("action", "list or open.");
    parser.addPositionalArgument("serial", "adb serial for open.", "[serial]");
    if (!parser.parse(arguments)) { QTextStream(stderr) << parser.errorText() << '\n'; return 2; }
    if (parser.isSet("help")) { QTextStream(stdout) << parser.helpText(); return 0; }
    const auto positional = parser.positionalArguments();
    const bool listing = positional == QStringList{"phone", "list"};
    const bool opening = positional.size() == 3 && positional[0] == "phone" && positional[1] == "open";
    if ((!listing && !opening) || (listing && parser.isSet("dry-run")) || (opening && parser.isSet("json"))) {
        QTextStream(stderr) << parser.helpText(); return 2;
    }
    PhoneManager phones;
    QEventLoop discovery;
    QObject::connect(&phones, &PhoneManager::devicesChanged, &discovery, &QEventLoop::quit);
    phones.refresh();
    discovery.exec();
    if (!phones.lastError().isEmpty()) { QTextStream(stderr) << phones.lastError() << '\n'; return 1; }
    if (listing) {
        QJsonArray devices;
        for (int row = 0; row < phones.rowCount(); ++row) {
            const auto index = phones.index(row);
            QJsonObject device;
            device["serial"] = phones.data(index, PhoneManager::SerialRole).toString();
            device["name"] = phones.data(index, PhoneManager::NameRole).toString();
            device["state"] = phones.data(index, PhoneManager::StateRole).toString();
            device["transport"] = phones.data(index, PhoneManager::TransportRole).toString();
            device["available"] = phones.data(index, PhoneManager::AvailableRole).toBool();
            devices.append(device);
            if (!parser.isSet("json")) QTextStream(stdout) << device["serial"].toString() << '\t' << device["state"].toString() << '\t' << device["name"].toString() << '\t' << device["transport"].toString() << '\n';
        }
        if (parser.isSet("json")) QTextStream(stdout) << QJsonDocument(devices).toJson(QJsonDocument::Compact) << '\n';
        return 0;
    }
    const auto command = phones.previewCommand(positional[2]);
    if (command.isEmpty()) { QTextStream(stderr) << "Phone serial was not found. Run porta phone list.\n"; return 1; }
    if (parser.isSet("dry-run")) { QTextStream(stdout) << command << '\n'; return 0; }
    QEventLoop playback;
    int result = 1;
    QObject::connect(&phones, &PhoneManager::logMessage, &playback, [](const QString& text) { QTextStream(stderr) << text; });
    QObject::connect(&phones, &PhoneManager::streamFinished, &playback, [&](int code) { result = code; playback.quit(); });
    QObject::connect(&phones, &PhoneManager::openFinished, &playback, [&](const QString&, bool success) { if (!success) playback.quit(); });
    QObject::connect(&phones, &PhoneManager::activeChanged, &playback, [&] { if (phones.activeSerial().isEmpty()) playback.quit(); });
    if (!phones.open(positional[2])) { QTextStream(stderr) << phones.lastError() << '\n'; return 1; }
    playback.exec();
    if (!phones.lastError().isEmpty()) QTextStream(stderr) << phones.lastError() << '\n';
    return result;
}
