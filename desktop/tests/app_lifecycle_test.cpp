// Link with application objects except main.o. Exercise the production entry
// point, QML, background services and teardown without adding a runtime hook.
#define main portaMain
#include "../app/main.cpp"
#undef main

#include <QTemporaryDir>
#include <QTimer>
#include <QWindow>
#include <QQmlExpression>
#include <cassert>

static QString mode;
static QElapsedTimer closeTime;
static bool streamFinished = true;

static void scheduleClose()
{
    QTimer::singleShot(1000, qApp, [] {
        for (auto* window : QGuiApplication::topLevelWindows()) {
            if (window->title() == "Porta" && window->isVisible()) {
                const auto root = qEnvironmentVariable("PORTA_LIFECYCLE_ROOT");
                assert(QFile::exists(root + "/host-started"));
                assert(QFile::exists(root + "/discovery-started"));
                if (mode == "auxiliary") {
                    // A native/auxiliary top-level window must not retain Porta.
                    auto* auxiliary = new QWindow();
                    auxiliary->show();
                    QObject::connect(qApp, &QCoreApplication::aboutToQuit, auxiliary, &QObject::deleteLater);
                }
                if (mode == "phone-stream") {
                    auto* engine = qmlEngine(window);
                    assert(engine);
                    auto* phones = engine->singletonInstance<PhoneManager*>(qmlTypeId("PhoneManager", 1, 0, "PhoneManager"));
                    assert(phones);
                    // Model an established scrcpy stream; backend process/lease
                    // behavior is covered separately by phonebackend_test.
                    phones->m_ActiveSerial = "fake-active-stream";
                    streamFinished = false;
                    QTimer::singleShot(300, qApp, [window, phones] {
                        assert(!window->isVisible());
                        streamFinished = true;
                        phones->m_ActiveSerial.clear();
                        emit phones->activeChanged();
                    });
                }
                if (mode == "pc-stream") {
                    // The real stream uses an SDL window, so model its QML
                    // lifecycle state without a host or a visible stream.
                    QQmlExpression expression(qmlContext(window), window,
                        "stackView.push(Qt.createQmlObject('import QtQuick; Item { property bool streamStarted: true; property bool sessionRunning: true }', window))");
                    expression.evaluate();
                    assert(!expression.hasError());
                    streamFinished = false;
                    QTimer::singleShot(300, qApp, [window] {
                        assert(!window->isVisible());
                        streamFinished = true;
                        QQmlExpression finished(qmlContext(window), window, "stackView.currentItem.sessionRunning = false");
                        finished.evaluate();
                        assert(!finished.hasError());
                        window->show();
                        window->close();
                    });
                }
                closeTime.start();
                window->close();
                return;
            }
        }
        qFatal("Main window was not found");
    });
    QObject::connect(qApp, &QCoreApplication::aboutToQuit, [] {
        assert(streamFinished);
        qInfo() << "Lifecycle: aboutToQuit";
    });
    QTimer::singleShot(5000, qApp, [] { qFatal("Closing the main window did not quit within four seconds"); });
}
Q_COREAPP_STARTUP_FUNCTION(scheduleClose)

int main(int argc, char** argv)
{
    QTemporaryDir isolated(qEnvironmentVariable("PORTA_LIFECYCLE_TEMP_ROOT", QDir::tempPath()) + "/porta-lifecycle-XXXXXX");
    assert(isolated.isValid());
    for (const auto* name : {"config", "cache", "data", "runtime", "bin"})
        assert(QDir().mkpath(isolated.path() + "/" + name));
    QFile::setPermissions(isolated.path() + "/runtime", QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    qputenv("XDG_CONFIG_HOME", (isolated.path() + "/config").toUtf8());
    qputenv("XDG_CACHE_HOME", (isolated.path() + "/cache").toUtf8());
    qputenv("XDG_DATA_HOME", (isolated.path() + "/data").toUtf8());
    qputenv("XDG_RUNTIME_DIR", (isolated.path() + "/runtime").toUtf8());
    auto fake = [&](const QString& name, const QByteArray& script) {
        QFile file(isolated.path() + "/bin/" + name);
        assert(file.open(QIODevice::WriteOnly));
        assert(file.write(script) == script.size());
        file.close();
        assert(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    };
    qputenv("PORTA_LIFECYCLE_ROOT", isolated.path().toUtf8());
    fake("porta-hostctl", "#!/bin/sh\n: > \"$PORTA_LIFECYCLE_ROOT/host-started\"\nexec /bin/sleep 30\n");
    fake("adb", "#!/bin/sh\nif [ \"$1\" = version ]; then echo 'Android Debug Bridge version 1.0.41'; else : > \"$PORTA_LIFECYCLE_ROOT/discovery-started\"; exec /bin/sleep 30; fi\n");
    qputenv("PATH", (isolated.path() + "/bin:/usr/bin:/bin").toUtf8());
    qputenv("PORTA_ADB", (isolated.path() + "/bin/adb").toUtf8());
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QUICK_BACKEND", "software");
    qputenv("QT_QUICK_CONTROLS_STYLE", "Basic");
    qputenv("SDL_VIDEODRIVER", "dummy");
    mode = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QStringLiteral("normal");
    int appArgc = 1;
    const int result = portaMain(appArgc, argv);
    qInfo() << "Lifecycle: full shutdown after close (ms):" << closeTime.elapsed();
    assert(closeTime.isValid() && closeTime.elapsed() < 3000);
    return result;
}
