// Link with app objects except main.o, as with streamingpreferences_test.cpp.
// Run with QT_QPA_PLATFORM=offscreen; no stream or local host service is started.
#include "../app/streaming/session.h"
#include <QGuiApplication>
#include <QAtomicInt>
#include <QFile>
#include <QSettings>
#include <QTemporaryDir>
#include <cassert>
#include <iostream>

QAtomicInt g_AsyncLoggingEnabled;

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    QTemporaryDir directory;
    assert(directory.isValid());
    qputenv("XDG_RUNTIME_DIR", directory.path().toUtf8());
    qputenv("PATH", directory.path().toUtf8());
    QCoreApplication::setOrganizationName("PortaTest");
    QCoreApplication::setApplicationName("LocalRoleSession");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory.path());
    QFile command(directory.path() + "/porta-hostctl");
    assert(command.open(QIODevice::WriteOnly));
    command.write("#!/bin/sh\nprintf '%s\\n' '{\"busy\":true}'\n");
    command.close();
    assert(command.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    NvApp remoteApp;
    Session session(nullptr, remoteApp);
    QString error;
    QObject::connect(&session, &Session::displayLaunchError, &app, [&](const QString& message) { error = message; });
    // A null computer/window makes this a useful ordering regression: the
    // incoming-role refusal must happen before touching stream or SDL state.
    assert(!session.initialize(nullptr));
    assert(error.contains("being controlled"));
    assert(!OutgoingRoleLease::active());
    std::cout << "Desktop session rejects incoming-host busy state before starting a stream\n";
}
