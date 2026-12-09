#include "streamingpreferences.h"
#include <QDir>
#include <QFile>
#include <QVariantMap>
#include "utils.h"
#include "streaming/streamutils.h"

#include <QSettings>
#include <QGuiApplication>
#include <QScreen>
#include <QTranslator>
#include <QCoreApplication>
#include <QLocale>
#include <QReadWriteLock>
#include <QtMath>
#include <QDateTime>

#include <QtDebug>

#define SER_STREAMSETTINGS "streamsettings"
#define SER_WIDTH "width"
#define SER_HEIGHT "height"
#define SER_FPS "fps"
#define SER_BITRATE "bitrate"
#define SER_UNLOCK_BITRATE "unlockbitrate"
#define SER_AUTOADJUSTBITRATE "autoadjustbitrate"
#define SER_FULLSCREEN "fullscreen"
#define SER_VSYNC "vsync"
#define SER_GAMEOPTS "gameopts"
#define SER_HOSTAUDIO "hostaudio"
#define SER_MICROPHONE "microphone"
#define SER_CAMERA "camera"
#define SER_CAMERA_DEVICE "cameraDevice"
#define SER_MULTICONT "multicontroller"
#define SER_AUDIOCFG "audiocfg"
#define SER_VIDEOCFG "videocfg"
#define SER_HDR "hdr"
#define SER_YUV444 "yuv444"
#define SER_VIDEODEC "videodec"
#define SER_WINDOWMODE "windowmode"
#define SER_MDNS "mdns"
#define SER_QUITAPPAFTER "quitAppAfter"
#define SER_ABSMOUSEMODE "mouseacceleration"
#define SER_ABSTOUCHMODE "abstouchmode"
#define SER_STARTWINDOWED "startwindowed"
#define SER_FRAMEPACING "framepacing"
#define SER_CONNWARNINGS "connwarnings"
#define SER_CONFWARNINGS "confwarnings"
#define SER_UIDISPLAYMODE "uidisplaymode"
#define SER_RICHPRESENCE "richpresence"
#define SER_GAMEPADMOUSE "gamepadmouse"
#define SER_DEFAULTVER "defaultver"
#define SER_PACKETSIZE "packetsize"
#define SER_DETECTNETBLOCKING "detectnetblocking"
#define SER_SHOWPERFOVERLAY "showperfoverlay"
#define SER_SWAPMOUSEBUTTONS "swapmousebuttons"
#define SER_MUTEONFOCUSLOSS "muteonfocusloss"
#define SER_BACKGROUNDGAMEPAD "backgroundgamepad"
#define SER_REVERSESCROLL "reversescroll"
#define SER_SWAPFACEBUTTONS "swapfacebuttons"
#define SER_CAPTURESYSKEYS "capturesyskeys"
#define SER_KEEPAWAKE "keepawake"
#define SER_LANGUAGE "language"
#define SER_RENDERER "renderer"
#define SER_AUTORESOLUTION "autoresolution"
#define SER_AUTOFPS "autofps"
#define SER_DESKTOPGESTURES "desktopgestures"
#define SER_STARTUPHOST "startuphost"
#define SER_STARTUPHOST_OPT_IN "startuphostOptIn"
#define SER_HASPAIRED "haspaired"
#define SER_HINTSHOWNCOUNT "gesturehintshown"
#define SER_GESTUREROUNDTRIP "gestureroundtrip"
#define SER_LASTUSED_PREFIX "lastused/"

#define CURRENT_DEFAULT_VER 3

static StreamingPreferences* s_GlobalPrefs;

Q_GLOBAL_STATIC(QReadWriteLock, s_GlobalPrefsLock)

StreamingPreferences::StreamingPreferences(QQmlEngine *qmlEngine)
    : m_QmlEngine(qmlEngine)
{
    reload();
}

StreamingPreferences* StreamingPreferences::get(QQmlEngine *qmlEngine)
{
    {
        QReadLocker readGuard(s_GlobalPrefsLock);

        // If we have a preference object and it's associated with a QML engine or
        // if the caller didn't specify a QML engine, return the existing object.
        if (s_GlobalPrefs && (s_GlobalPrefs->m_QmlEngine || !qmlEngine)) {
            // The lifetime logic here relies on the QML engine also being a singleton.
            Q_ASSERT(!qmlEngine || s_GlobalPrefs->m_QmlEngine == qmlEngine);
            return s_GlobalPrefs;
        }
    }

    {
        QWriteLocker writeGuard(s_GlobalPrefsLock);

        // If we already have an preference object but the QML engine is now available,
        // associate the QML engine with the preferences.
        if (s_GlobalPrefs) {
            if (!s_GlobalPrefs->m_QmlEngine) {
                s_GlobalPrefs->m_QmlEngine = qmlEngine;
            }
            else {
                // We could reach this codepath if another thread raced with us
                // and created the object while we were outside the pref lock.
                Q_ASSERT(!qmlEngine || s_GlobalPrefs->m_QmlEngine == qmlEngine);
            }
        }
        else {
            s_GlobalPrefs = new StreamingPreferences(qmlEngine);
        }

        return s_GlobalPrefs;
    }
}

void StreamingPreferences::reload()
{
    QSettings settings;

    int defaultVer = settings.value(SER_DEFAULTVER, 0).toInt();

#ifdef Q_OS_DARWIN
    recommendedFullScreenMode = WindowMode::WM_FULLSCREEN_DESKTOP;
#else
    // Wayland doesn't support modesetting, so use fullscreen desktop mode
    // unless we have a slow GPU (which can take advantage of wp_viewporter
    // to reduce GPU load with lower resolution video streams).
    if (WMUtils::isRunningWayland() && !WMUtils::isGpuSlow()) {
        recommendedFullScreenMode = WindowMode::WM_FULLSCREEN_DESKTOP;
    }
    else {
        recommendedFullScreenMode = WindowMode::WM_FULLSCREEN;
    }
#endif

    // "Automatic" resolution and frame rate follow this client's display.
    autoResolution = settings.value(SER_AUTORESOLUTION, true).toBool();
    autoFps = settings.value(SER_AUTOFPS, true).toBool();
    const QSize nativeSize = nativeResolution();
    // Automatic mode has no stored dimensions/rate; remove migrated cached values.
    if (autoResolution) {
        settings.remove(SER_WIDTH);
        settings.remove(SER_HEIGHT);
    }
    if (autoFps) settings.remove(SER_FPS);
    width = autoResolution ? nativeSize.width() : settings.value(SER_WIDTH, nativeSize.width()).toInt();
    height = autoResolution ? nativeSize.height() : settings.value(SER_HEIGHT, nativeSize.height()).toInt();
    fps = autoFps ? nativeRefreshRate() : settings.value(SER_FPS, nativeRefreshRate()).toInt();
    // Version 3 promotes the old default once, including saved false values.
    enableYUV444 = defaultVer < 3 || settings.value(SER_YUV444, true).toBool();
    // "Automatic" quality recalculates the bitrate for the current mode.
    autoAdjustBitrate = settings.value(SER_AUTOADJUSTBITRATE, true).toBool();
    bitrateKbps = autoAdjustBitrate ? recommendedBitrate(width, height, fps, enableYUV444)
                                    : settings.value(SER_BITRATE, recommendedBitrate(width, height, fps, enableYUV444)).toInt();
    unlockBitrate = settings.value(SER_UNLOCK_BITRATE, false).toBool();
    enableVsync = settings.value(SER_VSYNC, false).toBool();
    gameOptimizations = settings.value(SER_GAMEOPTS, false).toBool();
    playAudioOnHost = settings.value(SER_HOSTAUDIO, false).toBool();
    microphone = settings.value(SER_MICROPHONE, true).toBool();
    camera = settings.value(SER_CAMERA, true).toBool();
    cameraDevice = settings.value(SER_CAMERA_DEVICE).toString();
    multiController = settings.value(SER_MULTICONT, true).toBool();
    enableMdns = settings.value(SER_MDNS, true).toBool();
    quitAppAfter = settings.value(SER_QUITAPPAFTER, false).toBool();
    absoluteMouseMode = settings.value(SER_ABSMOUSEMODE, true).toBool();
    absoluteTouchMode = settings.value(SER_ABSTOUCHMODE, true).toBool();
    framePacing = settings.value(SER_FRAMEPACING, false).toBool();
    connectionWarnings = settings.value(SER_CONNWARNINGS, true).toBool();
    configurationWarnings = settings.value(SER_CONFWARNINGS, true).toBool();
    richPresence = settings.value(SER_RICHPRESENCE, true).toBool();
    gamepadMouse = settings.value(SER_GAMEPADMOUSE, true).toBool();
    detectNetworkBlocking = settings.value(SER_DETECTNETBLOCKING, true).toBool();
    showPerformanceOverlay = settings.value(SER_SHOWPERFOVERLAY, false).toBool();
    packetSize = settings.value(SER_PACKETSIZE, 0).toInt();
    swapMouseButtons = settings.value(SER_SWAPMOUSEBUTTONS, false).toBool();
    muteOnFocusLoss = settings.value(SER_MUTEONFOCUSLOSS, false).toBool();
    backgroundGamepad = settings.value(SER_BACKGROUNDGAMEPAD, false).toBool();
    reverseScrollDirection = settings.value(SER_REVERSESCROLL, false).toBool();
    swapFaceButtons = settings.value(SER_SWAPFACEBUTTONS, false).toBool();
    keepAwake = settings.value(SER_KEEPAWAKE, true).toBool();
    enableHdr = settings.value(SER_HDR, false).toBool();
    captureSysKeysMode = static_cast<CaptureSysKeysMode>(settings.value(SER_CAPTURESYSKEYS,
                                                         static_cast<int>(CaptureSysKeysMode::CSK_FULLSCREEN)).toInt());
    audioConfig = static_cast<AudioConfig>(settings.value(SER_AUDIOCFG,
                                                  static_cast<int>(AudioConfig::AC_STEREO)).toInt());
    videoCodecConfig = static_cast<VideoCodecConfig>(settings.value(SER_VIDEOCFG,
                                                  static_cast<int>(VideoCodecConfig::VCC_AUTO)).toInt());
    videoDecoderSelection = static_cast<VideoDecoderSelection>(settings.value(SER_VIDEODEC,
                                                  static_cast<int>(VideoDecoderSelection::VDS_AUTO)).toInt());
    rendererSelection = static_cast<RendererSelection>(settings.value(SER_RENDERER,
                                                  static_cast<int>(RendererSelection::RS_AUTO)).toInt());
    windowMode = static_cast<WindowMode>(settings.value(SER_WINDOWMODE,
                                                        // Try to load from the old preference value too
                                                        static_cast<int>(settings.value(SER_FULLSCREEN, true).toBool() ?
                                                                             recommendedFullScreenMode : WindowMode::WM_WINDOWED)).toInt());
    uiDisplayMode = static_cast<UIDisplayMode>(settings.value(SER_UIDISPLAYMODE,
                                               static_cast<int>(settings.value(SER_STARTWINDOWED, true).toBool() ? UIDisplayMode::UI_WINDOWED
                                                                                                                 : UIDisplayMode::UI_MAXIMIZED)).toInt());
    // Follow the system locale; Spanish ships as a translation.
    language = static_cast<Language>(settings.value(SER_LANGUAGE,
                                                    static_cast<int>(Language::LANG_AUTO)).toInt());
    desktopGestures = settings.value(SER_DESKTOPGESTURES, true).toBool();
    // Older Porta builds saved a startup host without explicit consent. Migrate
    // before exposing it to QML, even when the user never opens Settings/saves.
    // The versioned marker also records a deliberate choice to leave it off.
    if (settings.value(SER_STARTUPHOST_OPT_IN, 0).toInt() < 1) {
        settings.remove(SER_STARTUPHOST);
        settings.setValue(SER_STARTUPHOST_OPT_IN, 1);
        settings.sync();
    }
    startupHost = settings.value(SER_STARTUPHOST, QString()).toString();
    hasPaired = settings.value(SER_HASPAIRED, false).toBool();
    if (!hasPaired) {
        // A host with a pinned certificate was paired before (e.g. a migrated
        // Moonlight configuration), so this is not a first run.
        const int hosts = settings.beginReadArray("hosts");
        for (int i = 0; i < hosts && !hasPaired; i++) {
            settings.setArrayIndex(i);
            hasPaired = !settings.value("srvcert").toByteArray().isEmpty();
        }
        settings.endArray();
    }
    gestureHintShownCount = settings.value(SER_HINTSHOWNCOUNT, 0).toInt();
    gestureRoundTripDone = settings.value(SER_GESTUREROUNDTRIP, false).toBool();


    // Perform default settings updates as required based on last default version
    const WindowMode previousWindowMode = windowMode;
    if (defaultVer < 1) {
#ifdef Q_OS_DARWIN
        // Update window mode setting on macOS from full-screen (old default) to borderless windowed (new default)
        if (windowMode == WindowMode::WM_FULLSCREEN) {
            windowMode = WindowMode::WM_FULLSCREEN_DESKTOP;
        }
#endif
    }
    if (defaultVer < 2) {
        if (windowMode == WindowMode::WM_FULLSCREEN && WMUtils::isRunningWayland()) {
            windowMode = WindowMode::WM_FULLSCREEN_DESKTOP;
        }
    }

    if (defaultVer < 3) {
        // Make the migration durable without a UI save, so a later opt-out
        // survives reload(). Persist earlier window-mode migrations as well
        // before advancing their shared version marker.
        if (windowMode != previousWindowMode) settings.setValue(SER_WINDOWMODE, static_cast<int>(windowMode));
        settings.setValue(SER_YUV444, enableYUV444);
        settings.setValue(SER_DEFAULTVER, CURRENT_DEFAULT_VER);
        settings.sync();
    }

    // Fixup VCC value to the new settings format with codec and HDR separate
    if (videoCodecConfig == VCC_FORCE_HEVC_HDR_DEPRECATED) {
        videoCodecConfig = VCC_AUTO;
        enableHdr = true;
    }
}

bool StreamingPreferences::retranslate()
{
    static QTranslator* translator = nullptr;

#if QT_VERSION < QT_VERSION_CHECK(5, 10, 0)
    if (m_QmlEngine != nullptr) {
        // Dynamic retranslation is not supported until Qt 5.10
        return false;
    }
#endif

    QTranslator* newTranslator = new QTranslator();
    QString languageSuffix = getSuffixFromLanguage(language);

    // Remove the old translator, even if we can't load a new one.
    // Otherwise we'll be stuck with the old translated values instead
    // of defaulting to English.
    if (translator != nullptr) {
        QCoreApplication::removeTranslator(translator);
        delete translator;
        translator = nullptr;
    }

    if (newTranslator->load(QString(":/languages/qml_") + languageSuffix)) {
        qInfo() << "Successfully loaded translation for" << languageSuffix;

        translator = newTranslator;
        QCoreApplication::installTranslator(translator);
    }
    else {
        qInfo() << "No translation available for" << languageSuffix;
        delete newTranslator;
    }

    if (m_QmlEngine != nullptr) {
#if QT_VERSION >= QT_VERSION_CHECK(5, 10, 0)
        // This is a dynamic retranslation from the settings page.
        // We have to kick the QML engine into reloading our text.
        m_QmlEngine->retranslate();
#else
        // Unreachable below Qt 5.10 due to the check above
        Q_ASSERT(false);
#endif
    }
    else {
        // This is a translation from a non-QML context, which means
        // it is probably app startup. There's nothing to refresh.
    }

    return true;
}

QString StreamingPreferences::getSuffixFromLanguage(StreamingPreferences::Language lang)
{
    switch (lang)
    {
    case LANG_DE:
        return "de";
    case LANG_EN:
        return "en";
    case LANG_FR:
        return "fr";
    case LANG_ZH_CN:
        return "zh_CN";
    case LANG_NB_NO:
        return "nb_NO";
    case LANG_RU:
        return "ru";
    case LANG_ES:
        return "es";
    case LANG_JA:
        return "ja";
    case LANG_VI:
        return "vi";
    case LANG_TH:
        return "th";
    case LANG_KO:
        return "ko";
    case LANG_HU:
        return "hu";
    case LANG_NL:
        return "nl";
    case LANG_SV:
        return "sv";
    case LANG_TR:
        return "tr";
    case LANG_UK:
        return "uk";
    case LANG_ZH_TW:
        return "zh_TW";
    case LANG_PT:
        return "pt";
    case LANG_PT_BR:
        return "pt_BR";
    case LANG_EL:
        return "el";
    case LANG_IT:
        return "it";
    case LANG_HI:
        return "hi";
    case LANG_PL:
        return "pl";
    case LANG_CS:
        return "cs";
    case LANG_HE:
        return "he";
    case LANG_CKB:
        return "ckb";
    case LANG_LT:
        return "lt";
    case LANG_ET:
        return "et";
    case LANG_BG:
        return "bg";
    case LANG_EO:
        return "eo";
    case LANG_TA:
        return "ta";
    case LANG_AUTO:
    default:
        return QLocale::system().name();
    }
}

void StreamingPreferences::save()
{
    QSettings settings;

    if (autoResolution) {
        settings.remove(SER_WIDTH);
        settings.remove(SER_HEIGHT);
    }
    else {
        settings.setValue(SER_WIDTH, width);
        settings.setValue(SER_HEIGHT, height);
    }
    if (autoFps) settings.remove(SER_FPS);
    else settings.setValue(SER_FPS, fps);
    settings.setValue(SER_BITRATE, bitrateKbps);
    settings.setValue(SER_UNLOCK_BITRATE, unlockBitrate);
    settings.setValue(SER_AUTOADJUSTBITRATE, autoAdjustBitrate);
    settings.setValue(SER_VSYNC, enableVsync);
    settings.setValue(SER_GAMEOPTS, gameOptimizations);
    settings.setValue(SER_HOSTAUDIO, playAudioOnHost);
    settings.setValue(SER_MICROPHONE, microphone);
    settings.setValue(SER_CAMERA, camera);
    settings.setValue(SER_CAMERA_DEVICE, cameraDevice);
    settings.setValue(SER_MULTICONT, multiController);
    settings.setValue(SER_MDNS, enableMdns);
    settings.setValue(SER_QUITAPPAFTER, quitAppAfter);
    settings.setValue(SER_ABSMOUSEMODE, absoluteMouseMode);
    settings.setValue(SER_ABSTOUCHMODE, absoluteTouchMode);
    settings.setValue(SER_FRAMEPACING, framePacing);
    settings.setValue(SER_CONNWARNINGS, connectionWarnings);
    settings.setValue(SER_CONFWARNINGS, configurationWarnings);
    settings.setValue(SER_RICHPRESENCE, richPresence);
    settings.setValue(SER_GAMEPADMOUSE, gamepadMouse);
    settings.setValue(SER_PACKETSIZE, packetSize);
    settings.setValue(SER_DETECTNETBLOCKING, detectNetworkBlocking);
    settings.setValue(SER_SHOWPERFOVERLAY, showPerformanceOverlay);
    settings.setValue(SER_AUDIOCFG, static_cast<int>(audioConfig));
    settings.setValue(SER_HDR, enableHdr);
    settings.setValue(SER_YUV444, enableYUV444);
    settings.setValue(SER_VIDEOCFG, static_cast<int>(videoCodecConfig));
    settings.setValue(SER_VIDEODEC, static_cast<int>(videoDecoderSelection));
    settings.setValue(SER_RENDERER, static_cast<int>(rendererSelection));
    settings.setValue(SER_WINDOWMODE, static_cast<int>(windowMode));
    settings.setValue(SER_UIDISPLAYMODE, static_cast<int>(uiDisplayMode));
    settings.setValue(SER_LANGUAGE, static_cast<int>(language));
    settings.setValue(SER_DEFAULTVER, CURRENT_DEFAULT_VER);
    settings.setValue(SER_SWAPMOUSEBUTTONS, swapMouseButtons);
    settings.setValue(SER_MUTEONFOCUSLOSS, muteOnFocusLoss);
    settings.setValue(SER_BACKGROUNDGAMEPAD, backgroundGamepad);
    settings.setValue(SER_REVERSESCROLL, reverseScrollDirection);
    settings.setValue(SER_SWAPFACEBUTTONS, swapFaceButtons);
    settings.setValue(SER_CAPTURESYSKEYS, captureSysKeysMode);
    settings.setValue(SER_KEEPAWAKE, keepAwake);
    settings.setValue(SER_AUTORESOLUTION, autoResolution);
    settings.setValue(SER_AUTOFPS, autoFps);
    settings.setValue(SER_DESKTOPGESTURES, desktopGestures);
    settings.setValue(SER_STARTUPHOST, startupHost);
    settings.setValue(SER_STARTUPHOST_OPT_IN, qMax(1, settings.value(SER_STARTUPHOST_OPT_IN, 0).toInt()));
    settings.setValue(SER_HASPAIRED, hasPaired);
}

// Qt may round Wayland's fractional output scale up to an integer DPR.
// SDL's first mode is the unscaled output mode (also used for stream windows).
// Query without creating a window and balance our video subsystem reference.
static bool waylandNativeMode(SDL_DisplayMode& mode, const QScreen* screen)
{
    if (!WMUtils::isRunningWayland() || SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) return false;
    bool found = false;
    if (qstrcmp(SDL_GetCurrentVideoDriver(), "wayland") == 0) {
        int display = screen ? -1 : 0;
        if (screen) {
            for (int i = 0; i < SDL_GetNumVideoDisplays(); i++) {
                const QString name = QString::fromUtf8(SDL_GetDisplayName(i));
                if (name == screen->name() || name.endsWith(" " + screen->name())) {
                    display = i;
                    break;
                }
            }
        }
        SDL_Rect safeArea;
        found = display >= 0 && StreamUtils::getNativeDesktopMode(display, &mode, &safeArea);
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return found && mode.w > 0 && mode.h > 0;
}

void StreamingPreferences::refreshAutomaticSettings(const QScreen* screen)
{
    const QSize oldSize(width, height);
    const int oldFps = fps, oldBitrate = bitrateKbps;
    if (autoResolution) {
        const QSize size = nativeResolution(screen);
        width = size.width();
        height = size.height();
    }
    if (autoFps) fps = nativeRefreshRate(screen);
    if (autoAdjustBitrate) bitrateKbps = recommendedBitrate(width, height, fps, enableYUV444);
    if (oldSize != QSize(width, height) || oldFps != fps) emit displayModeChanged();
    if (oldBitrate != bitrateKbps) emit bitrateChanged();
}

QSize StreamingPreferences::nativeResolution()
{
    return nativeResolution(QGuiApplication::primaryScreen());
}

QSize StreamingPreferences::nativeResolution(const QScreen* screen)
{
    if (!screen) screen = QGuiApplication::primaryScreen();
    SDL_DisplayMode mode;
    if (waylandNativeMode(mode, screen)) {
        return QSize(mode.w & ~1, mode.h & ~1);
    }
    if (screen == nullptr) {
        return QSize(1920, 1080);
    }

    // Physical pixels; even dimensions are required by the video encoders.
    const QSize size = screen->size() * screen->devicePixelRatio();
    return QSize(size.width() & ~1, size.height() & ~1);
}

int StreamingPreferences::nativeRefreshRate()
{
    return nativeRefreshRate(QGuiApplication::primaryScreen());
}

int StreamingPreferences::nativeRefreshRate(const QScreen* screen)
{
    if (!screen) screen = QGuiApplication::primaryScreen();
    SDL_DisplayMode mode;
    if (waylandNativeMode(mode, screen) && mode.refresh_rate > 1) return mode.refresh_rate;
    return screen && screen->refreshRate() > 1 ? qRound(screen->refreshRate()) : 60;
}

int StreamingPreferences::recommendedBitrate(int width, int height, int fps, bool yuv444)
{
    return qMax(10000, qRound(getDefaultBitrate(width, height, fps, yuv444) / 10000.0) * 10000);
}

void StreamingPreferences::resetToDefaults()
{
    QSettings settings;
    for (const char* key : {SER_WIDTH, SER_HEIGHT, SER_FPS, SER_BITRATE, SER_UNLOCK_BITRATE,
                            SER_AUTOADJUSTBITRATE, SER_FULLSCREEN, SER_VSYNC, SER_GAMEOPTS,
                            SER_HOSTAUDIO, SER_MICROPHONE, SER_CAMERA, SER_CAMERA_DEVICE, SER_MULTICONT, SER_AUDIOCFG, SER_VIDEOCFG, SER_HDR,
                            SER_YUV444, SER_VIDEODEC, SER_WINDOWMODE, SER_MDNS, SER_QUITAPPAFTER,
                            SER_ABSMOUSEMODE, SER_ABSTOUCHMODE, SER_FRAMEPACING, SER_CONNWARNINGS,
                            SER_SHOWPERFOVERLAY, SER_MUTEONFOCUSLOSS, SER_CAPTURESYSKEYS,
                            SER_KEEPAWAKE, SER_LANGUAGE, SER_RENDERER, SER_AUTORESOLUTION,
                            SER_AUTOFPS, SER_DESKTOPGESTURES}) {
        settings.remove(QLatin1String(key));
    }
    settings.sync();
    reload();

    emit displayModeChanged();
    emit bitrateChanged();
    emit unlockBitrateChanged();
    emit autoAdjustBitrateChanged();
    emit enableVsyncChanged();
    emit gameOptimizationsChanged();
    emit playAudioOnHostChanged();
    emit microphoneChanged();
    emit cameraChanged();
    emit cameraDeviceChanged();
    emit multiControllerChanged();
    emit enableMdnsChanged();
    emit quitAppAfterChanged();
    emit absoluteMouseModeChanged();
    emit absoluteTouchModeChanged();
    emit audioConfigChanged();
    emit videoCodecConfigChanged();
    emit enableHdrChanged();
    emit enableYUV444Changed();
    emit videoDecoderSelectionChanged();
    emit windowModeChanged();
    emit framePacingChanged();
    emit connectionWarningsChanged();
    emit showPerformanceOverlayChanged();
    emit muteOnFocusLossChanged();
    emit captureSysKeysModeChanged();
    emit keepAwakeChanged();
    emit languageChanged();
    emit rendererSelectionChanged();
    emit desktopGesturesChanged();
}

void StreamingPreferences::recordHostUsed(const QString& uuid)
{
    if (uuid.isEmpty()) {
        return;
    }
    QSettings settings;
    settings.setValue(SER_LASTUSED_PREFIX + uuid, QDateTime::currentMSecsSinceEpoch());
}

qint64 StreamingPreferences::hostLastUsed(const QString& uuid)
{
    if (uuid.isEmpty()) {
        return 0;
    }
    QSettings settings;
    return settings.value(SER_LASTUSED_PREFIX + uuid, 0).toLongLong();
}

void StreamingPreferences::noteGestureHintShown()
{
    gestureHintShownCount++;
    QSettings settings;
    settings.setValue(SER_HINTSHOWNCOUNT, gestureHintShownCount);
}

void StreamingPreferences::noteGestureRoundTrip()
{
    if (gestureRoundTripDone) {
        return;
    }
    gestureRoundTripDone = true;
    QSettings settings;
    settings.setValue(SER_GESTUREROUNDTRIP, true);
}

int StreamingPreferences::getDefaultBitrate(int width, int height, int fps, bool /*yuv444*/)
{
    // Don't scale bitrate linearly beyond 60 FPS. It's definitely not a linear
    // bitrate increase for frame rate once we get to values that high.
    float frameRateFactor = (fps <= 60 ? fps : (qSqrt(fps / 60.f) * 60.f)) / 30.f;

    // TODO: Collect some empirical data to see if these defaults make sense.
    // We're just using the values that the Shield used, as we have for years.
    static const struct resTable {
        int pixels;
        int factor;
    } resTable[] {
        { 640 * 360, 1 },
        { 854 * 480, 2 },
        { 1280 * 720, 5 },
        { 1920 * 1080, 10 },
        { 2560 * 1440, 20 },
        { 3840 * 2160, 40 },
        { -1, -1 },
    };

    // Calculate the resolution factor by linear interpolation of the resolution table
    float resolutionFactor;
    int pixels = width * height;
    for (int i = 0;; i++) {
        if (pixels == resTable[i].pixels) {
            // We can bail immediately for exact matches
            resolutionFactor = resTable[i].factor;
            break;
        }
        else if (pixels < resTable[i].pixels) {
            if (i == 0) {
                // Never go below the lowest resolution entry
                resolutionFactor = resTable[i].factor;
            }
            else {
                // Interpolate between the entry greater than the chosen resolution (i) and the entry less than the chosen resolution (i-1)
                resolutionFactor = ((float)(pixels - resTable[i-1].pixels) / (resTable[i].pixels - resTable[i-1].pixels)) * (resTable[i].factor - resTable[i-1].factor) + resTable[i-1].factor;
            }
            break;
        }
        else if (resTable[i].pixels == -1) {
            // Never go above the highest resolution entry
            resolutionFactor = resTable[i-1].factor;
            break;
        }
    }

    // Compressed 4:4:4 does not need twice the bitrate of 4:2:0. Desktop
    // measurements at 2880x1800@120 found no gain above 80 Mbps. Keep the
    // same recommendation for both, including when negotiation falls back.

    return qRound(resolutionFactor * frameRateFactor) * 1000;
}

QVariantList StreamingPreferences::cameraDevices() const
{
    QVariantList devices{QVariantMap{{"text", tr("Automatic")}, {"value", ""}}};
#ifdef Q_OS_LINUX
    QDir directory("/sys/class/video4linux");
    QStringList seen;
    for (const auto& entry : directory.entryList({"video*"}, QDir::Dirs | QDir::NoDotAndDotDot)) {
        QFile file(directory.filePath(entry + "/name"));
        if (!file.open(QIODevice::ReadOnly)) continue;
        QString label = QString::fromUtf8(file.readAll()).trimmed();
        if (label.isEmpty() || label.contains("isys", Qt::CaseInsensitive) || seen.contains(label)) continue;
        seen.append(label);
        devices.append(QVariantMap{{"text", label}, {"value", "description:" + label}});
    }
#endif
    // Keep an unplugged explicit selection visible, rather than silently switching cameras.
    if (!cameraDevice.isEmpty()) {
        bool found = false;
        for (const auto& device : devices) found |= device.toMap().value("value").toString() == cameraDevice;
        if (!found) devices.append(QVariantMap{{"text", tr("Unavailable: %1").arg(cameraDevice.mid(12))}, {"value", cameraDevice}});
    }
    return devices;
}
