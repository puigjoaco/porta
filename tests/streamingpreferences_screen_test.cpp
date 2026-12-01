// Run with two screens in an offscreen platform config (see run_backend_review_tests.py).
#include "../app/settings/streamingpreferences.h"
#include <QGuiApplication>
#include <QScreen>
#include <QSettings>
#include <QTemporaryDir>
#include <QAtomicInt>
#include <cassert>
#include <iostream>

QAtomicInt g_AsyncLoggingEnabled;

// The offscreen plugin exposes screen geometry/DPI but fixes every refresh
// rate at 60. Supply fixture rates without requiring private Qt headers.
qreal QScreen::refreshRate() const
{
    return name() == "secondary" ? 144.0 : 60.0;
}

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    QTemporaryDir directory;
    assert(directory.isValid());
    QCoreApplication::setOrganizationName("PortaTest");
    QCoreApplication::setApplicationName("TargetScreen");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory.path());
    assert(app.screens().size() == 2);
    const auto primary = app.primaryScreen();
    const auto secondary = app.screens().at(1);
    assert(primary->name() == "primary" && secondary->name() == "secondary");
    auto prefs = StreamingPreferences::get();
    prefs->autoResolution = prefs->autoFps = prefs->autoAdjustBitrate = true;
    prefs->refreshAutomaticSettings(secondary);
    const auto expected = secondary->size() * secondary->devicePixelRatio();
    assert(prefs->width == (expected.width() & ~1) && prefs->height == (expected.height() & ~1));
    assert(prefs->fps == 144);
    assert(StreamingPreferences::nativeResolution() != QSize(prefs->width, prefs->height));
    assert(StreamingPreferences::nativeRefreshRate() == 60);
    assert(prefs->bitrateKbps == StreamingPreferences::recommendedBitrate(prefs->width, prefs->height, 144, prefs->enableYUV444));
    prefs->autoResolution = prefs->autoFps = false;
    prefs->width = 1600; prefs->height = 900; prefs->fps = 75;
    prefs->refreshAutomaticSettings(secondary);
    assert(prefs->width == 1600 && prefs->height == 900 && prefs->fps == 75);
    std::cout << "Automatic resolution, FPS and bitrate follow the target screen; explicit modes remain unchanged\n";
}
