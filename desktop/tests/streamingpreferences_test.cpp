#include "../app/settings/streamingpreferences.h"
#include "../app/cli/commandlineparser.h"
#include <QGuiApplication>
#include <QAtomicInt>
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
    QCoreApplication::setOrganizationName("PortaTest");
    QCoreApplication::setApplicationName("PortaTest");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory.path());
    QSettings settings;
    settings.setValue("autoresolution", true);
    settings.setValue("autofps", true);
    settings.setValue("width", 4114);
    settings.setValue("height", 2572);
    settings.setValue("fps", 999);
    settings.setValue("defaultver", 2);
    settings.setValue("yuv444", false);
    settings.setValue("startuphost", "legacy-host");
    settings.sync();
    auto prefs = StreamingPreferences::get();
    assert(prefs->enableYUV444); // Saved old default migrates once.
    settings.sync();
    assert(settings.value("defaultver").toInt() == 3);
    assert(settings.value("yuv444").toBool());
    prefs->reload();
    assert(prefs->enableYUV444); // Migration is durable without save().
    assert(prefs->startupHost.isEmpty());
    settings.sync();
    assert(!settings.contains("startuphost"));
    assert(settings.value("startuphostOptIn").toInt() == 1);
    // Migration is durable without a preferences save and runs only once.
    prefs->reload();
    assert(prefs->startupHost.isEmpty());
    prefs->startupHost = "chosen-host";
    prefs->save(); prefs->reload(); settings.sync();
    assert(prefs->startupHost == "chosen-host");
    assert(settings.value("startuphostOptIn").toInt() == 1);
    prefs->startupHost.clear();
    prefs->save(); prefs->reload();
    assert(prefs->startupHost.isEmpty());
    // A future marker must not be treated as legacy or downgraded on save.
    settings.setValue("startuphostOptIn", 2);
    settings.setValue("startuphost", "future-host");
    settings.sync(); prefs->reload();
    assert(prefs->startupHost == "future-host");
    prefs->save(); settings.sync();
    assert(settings.value("startuphostOptIn").toInt() == 2);
    settings.setValue("startuphostOptIn", 0);
    settings.sync(); prefs->reload(); settings.sync();
    assert(prefs->startupHost.isEmpty());
    assert(!settings.contains("startuphost"));
    assert(settings.value("startuphostOptIn").toInt() == 1);
    settings.remove("startuphostOptIn");
    settings.remove("startuphost");
    settings.sync(); prefs->reload(); settings.sync();
    assert(prefs->startupHost.isEmpty()); // A new installation remains off.
    assert(settings.value("startuphostOptIn").toInt() == 1);
    prefs->enableYUV444 = false;
    prefs->save(); prefs->reload();
    assert(!prefs->enableYUV444); // A later opt-out survives reload/save.
    settings.setValue("defaultver", 2);
    settings.setValue("yuv444", true);
    settings.sync(); prefs->reload();
    assert(prefs->enableYUV444); // Existing opt-in is retained, too.
    settings.setValue("defaultver", 2);
    settings.setValue("yuv444", false);
    settings.setValue("autoadjustbitrate", false);
    settings.setValue("bitrate", 150000);
    settings.sync(); prefs->reload();
    assert(prefs->enableYUV444 && !prefs->autoAdjustBitrate && prefs->bitrateKbps == 150000);
    settings.remove("autoadjustbitrate");
    settings.remove("bitrate");
    settings.remove("yuv444");
    settings.remove("defaultver");
    settings.sync(); prefs->reload();
    assert(prefs->enableYUV444); // Fresh install.
    for (const bool chroma : {false, true}) {
        assert(StreamingPreferences::recommendedBitrate(2880, 1800, 120, chroma) == 80000);
        assert(StreamingPreferences::recommendedBitrate(1920, 1080, 60, chroma) == 20000);
        assert(StreamingPreferences::recommendedBitrate(1920, 1080, 120, chroma) == 30000);
    }
    assert(prefs->microphone && prefs->camera);
    prefs->microphone = false;
    prefs->camera = false;
    prefs->cameraDevice = "description:Samsung Intel Camera";
    prefs->save(); prefs->reload();
    assert(!prefs->microphone && !prefs->camera);
    assert(prefs->cameraDevice == "description:Samsung Intel Camera");
    prefs->resetToDefaults();
    assert(prefs->microphone && prefs->camera);
    assert(prefs->cameraDevice.isEmpty());
    assert(prefs->enableYUV444);
    const auto native = StreamingPreferences::nativeResolution();
    assert(prefs->width == native.width() && prefs->height == native.height());
    assert(prefs->fps == StreamingPreferences::nativeRefreshRate());
    // Cached automatic values must be refreshed immediately before a session.
    prefs->width = 2; prefs->height = 2; prefs->fps = 1; prefs->bitrateKbps = 1;
    prefs->refreshAutomaticSettings();
    assert(prefs->width == native.width() && prefs->height == native.height());
    assert(prefs->fps == StreamingPreferences::nativeRefreshRate());
    assert(prefs->bitrateKbps == StreamingPreferences::recommendedBitrate(prefs->width, prefs->height, prefs->fps, prefs->enableYUV444));
    prefs->save(); settings.sync();
    assert(!settings.contains("width") && !settings.contains("height") && !settings.contains("fps"));
    prefs->autoResolution = prefs->autoFps = false;
    prefs->width = 1920; prefs->height = 1080; prefs->fps = 72;
    prefs->autoAdjustBitrate = false; prefs->bitrateKbps = 12345;
    prefs->refreshAutomaticSettings();
    assert(prefs->width == 1920 && prefs->height == 1080 && prefs->fps == 72 && prefs->bitrateKbps == 12345);
    prefs->save(); prefs->reload(); settings.sync();
    assert(prefs->width == 1920 && prefs->height == 1080 && prefs->fps == 72);
    assert(settings.value("width").toInt() == 1920 && settings.value("fps").toInt() == 72);
    prefs->autoResolution = prefs->autoFps = true;
    prefs->save(); prefs->reload(); settings.sync();
    assert(prefs->width == native.width() && prefs->height == native.height());
    assert(!settings.contains("width") && !settings.contains("height") && !settings.contains("fps"));
    prefs->autoResolution = prefs->autoFps = prefs->autoAdjustBitrate = true;
    StreamCommandLineParser parser;
    parser.parse({"porta", "stream", "fixture", "Desktop", "--resolution", "1600x900", "--fps", "75", "--bitrate", "36000"}, prefs);
    prefs->refreshAutomaticSettings();
    assert(prefs->width == 1600 && prefs->height == 900 && prefs->fps == 75 && prefs->bitrateKbps == 36000);
    assert(!prefs->autoResolution && !prefs->autoFps && !prefs->autoAdjustBitrate);
    std::cout << "Automatic mode migration, shared native dimensions and explicit mode preservation passed\n";
}
