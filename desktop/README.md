# Porta for Linux

Porta is a desktop-focused fork of [Moonlight Qt](https://github.com/moonlight-stream/moonlight-qt), based on upstream `a85f933e` (6.2.0). Upstream authors retain their copyrights; this fork remains GPLv3 or later. See [LICENSE](LICENSE).

Porta opens on the list of PCs. Clicking an online paired PC opens its `Desktop` app (case insensitive); that is the only way a stream starts, unless the user picks a PC under **Settings › When Porta opens** (off by default; if that PC is offline the list shows instead). The PC menu still offers **Applications**. Clicking an offline PC with a known MAC address only wakes it; the user connects once it is online. After pairing, Porta returns to the list.

The UI follows the system light/dark scheme and locale; Spanish ships as a translation. It uses the Inter typeface (SIL Open Font License 1.1, see `app/res/porta/OFL.txt`) and Material Symbols icons (Apache License 2.0).

Defaults use the primary display’s native pixel size and refresh rate, approximately 80 Mbps for 2880×1800 at 120 Hz, hardware HEVC 4:4:4 when supported by both PCs (enabled by default), automatic AV1/HEVC 4:2:0 fallback, no V-Sync or frame pacing, absolute mouse input, fullscreen system-key capture, and audio on the client. 4:4:4 uses the same automatic bitrate as 4:2:0; unsupported hosts or decoders retain the 4:2:0 codec and bitrate. Existing installs adopt 4:4:4 once; turning it off afterwards is retained. Settings override these defaults. LAN is tried before the last active/remote addresses; unreachable LAN connections fall back to the saved remote/manual address.

On Linux, **Settings › Sound › Microphone** forwards the default audio input to a compatible Porta Sunshine host (enabled by default). **Camera** is off by default; enable it before connecting to forward the default PipeWire camera, including MIPI cameras exposed through libcamera. Without a default, the available video source with the highest session priority is selected. PipeWire capture uses raw NV12, YUV or RGB frames and FFmpeg’s `libx264` encoder for up to 720p30 H.264. If PipeWire is unavailable or has no camera, Porta falls back to a V4L2 webcam supporting MJPEG or YUYV, skipping raw ISP/ISYS nodes. A busy or denied PipeWire camera does not trigger that fallback. Both devices run only during a negotiated streaming session, including while minimized, and close on disconnect. Missing or busy devices leave the desktop stream running. No microphone audio or camera frames are recorded to disk. These extensions require the shared `common/moonlight-common-c` source included in this repository; official hosts continue without them. Build with `libpipewire-0.3-dev` installed to enable PipeWire camera support.

On Linux, first launch copies an existing Moonlight configuration into `~/.config/Porta/Porta.conf`, retaining pairing and host records. The original is preserved. The migrated client starts with Porta’s desktop streaming defaults; subsequent settings changes are retained.

While streaming under KDE, three-finger touchpad swipes down minimize the stream and up restore fullscreen. Porta reads accessible evdev touchpads without grabbing them and uses KWin’s session D-Bus scripting API to activate only its own streaming window. The reader stops when streaming ends. Membership in the input group/access to the touchpad and KWin scripting are required; no privileges are requested at runtime. KWin may also process the same gesture. Ctrl+Alt+Shift+Q disconnects normally. In the first sessions a short hint shows these controls; it retires after the user has minimized and returned once.

Build out of tree with Qt 6, SDL2/SDL2_ttf, FFmpeg, OpenSSL, Opus, VAAPI, EGL, DRM, and Wayland development packages:

```sh
mkdir -p build
cd build
qmake6 /path/to/porta/desktop/moonlight-qt.pro CONFIG+=release CONFIG+=disable-libplacebo
make -j8
# Result: app/porta
```

The Linux desktop entry uses app ID `app.porta` and the dark Porta launcher icon in both system themes. In a Wayland session, run with `QT_QPA_PLATFORM=wayland` to select native Wayland; SDL follows Qt’s video platform. The VAAPI/EGL renderer provides hardware decoding without a frame-pacing queue. Porta updates are distributed through the combined Debian package; the upstream binary update prompt is disabled.

The gesture recognizer can be tested without a desktop:

```sh
g++ -std=c++17 tests/desktopgestures_test.cpp -o /tmp/porta-gesture-test
/tmp/porta-gesture-test
```

Input capture regression checks use no stream or shared input seat:

```sh
g++ -std=c++17 -UNDEBUG tests/input_health_test.cpp -o /tmp/porta-input-health
/tmp/porta-input-health
python3 tests/run_input_capture_test.py /absolute/path/to/build/app
~/.local/bin/heavy python3 tests/run_input_capture_wayland_test.py /absolute/path/to/build/app
```

The last check creates a private virtual KWin and injects only into its socket.
It verifies that a stale single-pixel SDL constraint is released and restored,
and that real SDL motion confirms recovery. It does not exercise hardware or
libinput's disable-while-typing. The watchdog requires sustained raw single-finger
motion without SDL motion; keyboard input, pressure and multi-finger gestures do
not count. Diagnostics distinguish raw motion, SDL motion, forwarding failures,
and possible typing suppression. `dwt=possible` is an inference from contact and
keyboard timing, not a measurement of the compositor's libinput state. A capture
setter returning success does not confirm restored motion.

The PipeWire camera test captures only a synthetic `videotestsrc` in a private
PipeWire/WirePlumber session with hardware monitors disabled:

```sh
g++ -std=c++17 -fPIC -UNDEBUG tests/camera_pipewire_test.cpp \
    app/streaming/video/cameraencoder.cpp app/streaming/video/camerapipewire.cpp \
    $(pkg-config --cflags --libs Qt6Core libavcodec libavutil libswscale libpipewire-0.3) \
    -pthread -o /tmp/porta-camera-pipewire-test
python3 tests/camera_pipewire_smoke.py /tmp/porta-camera-pipewire-test
```

---

# Moonlight PC

[Moonlight PC](https://moonlight-stream.org) is an open source PC client for NVIDIA GameStream and [Sunshine](https://github.com/LizardByte/Sunshine).

Moonlight also has mobile versions for [Android](https://github.com/moonlight-stream/moonlight-android) and [iOS](https://github.com/moonlight-stream/moonlight-ios).

You can follow development on our [Discord server](https://moonlight-stream.org/discord) and help translate Moonlight into your language on [Weblate](https://hosted.weblate.org/projects/moonlight/moonlight-qt/).

 [![Build](https://img.shields.io/github/actions/workflow/status/moonlight-stream/moonlight-qt/build.yml?branch=master)](https://github.com/moonlight-stream/moonlight-qt/actions/workflows/build.yml?query=branch%3Amaster)
 [![Downloads](https://img.shields.io/github/downloads/moonlight-stream/moonlight-qt/total)](https://github.com/moonlight-stream/moonlight-qt/releases)
 [![Translation Status](https://hosted.weblate.org/widgets/moonlight/-/moonlight-qt/svg-badge.svg)](https://hosted.weblate.org/projects/moonlight/moonlight-qt/)

## Features
 - Hardware accelerated video decoding on Windows, Mac, and Linux
 - H.264, HEVC, and AV1 codec support (AV1 requires Sunshine and a supported host GPU)
 - YUV 4:4:4 support (Sunshine only)
 - HDR streaming support
 - 7.1 surround sound audio support
 - 10-point multitouch support (Sunshine only)
 - Gamepad support with force feedback and motion controls for up to 16 players
 - Support for both pointer capture (for games) and direct mouse control (for remote desktop)
 - Support for passing system-wide keyboard shortcuts like Alt+Tab to the host
 
## Downloads
- [Windows, macOS, and Steam Link](https://github.com/moonlight-stream/moonlight-qt/releases)
- [Snap (for Ubuntu-based Linux distros)](https://snapcraft.io/moonlight)
- [Flatpak (for other Linux distros)](https://flathub.org/apps/details/com.moonlight_stream.Moonlight)
- [AppImage](https://github.com/moonlight-stream/moonlight-qt/releases)
- [Raspberry Pi 4 and 5](https://github.com/moonlight-stream/moonlight-docs/wiki/Installing-Moonlight-Qt-on-Raspberry-Pi-4)
- [Generic ARM 32-bit and 64-bit Debian packages](https://github.com/moonlight-stream/moonlight-docs/wiki/Installing-Moonlight-Qt-on-ARM%E2%80%90based-Single-Board-Computers) (not for Raspberry Pi)
- [Experimental RISC-V Debian packages](https://github.com/moonlight-stream/moonlight-docs/wiki/Installing-Moonlight-Qt-on-RISC%E2%80%90V-Single-Board-Computers)
- [NVIDIA Jetson and Nintendo Switch (Ubuntu L4T)](https://github.com/moonlight-stream/moonlight-docs/wiki/Installing-Moonlight-Qt-on-Linux4Tegra-(L4T)-Ubuntu)

### Nightly Builds
- [Downloads](https://nightly.link/moonlight-stream/moonlight-qt/workflows/build/master)

#### Special Thanks

[![Hosted By: Cloudsmith](https://img.shields.io/badge/OSS%20hosting%20by-cloudsmith-blue?logo=cloudsmith&style=flat-square)](https://cloudsmith.com)

Hosting for Moonlight's Debian and L4T package repositories is graciously provided for free by [Cloudsmith](https://cloudsmith.com).

## Building

### Windows Build Requirements
* Qt 6.11 SDK or later (earlier versions may work but are not officially supported)
* [Visual Studio 2026](https://visualstudio.microsoft.com/downloads/) (Community edition is fine)
* Select **MSVC** option during Qt installation. MinGW is not supported.
* [7-Zip](https://www.7-zip.org/) (only if building installers for non-development PCs)
* Graphics Tools (only if running debug builds)
  * Install "Graphics Tools" in the Optional Features page of the Windows Settings app.
  * Alternatively, run `dism /online /add-capability /capabilityname:Tools.Graphics.DirectX~~~~0.0.1.0` and reboot.

### macOS Build Requirements
* Qt 6.11 SDK or later (earlier versions may work but are not officially supported)
* Xcode 15 or later (earlier versions may work but are not officially supported)
* [create-dmg](https://github.com/sindresorhus/create-dmg) (only if building DMGs for use on non-development Macs)

### Linux/Unix Build Requirements
* Qt 6 is recommended, but Qt 5.12 or later is also supported (replace `qmake6` with `qmake` when using Qt 5).
* GCC or Clang
* FFmpeg 4.0 or later
* Install the required packages:
  * Debian/Ubuntu:
    * Base Requirements: `libegl1-mesa-dev libgl1-mesa-dev libopus-dev libsdl2-dev libsdl2-ttf-dev libssl-dev libavcodec-dev libavformat-dev libswscale-dev libva-dev libvdpau-dev libxkbcommon-dev wayland-protocols libdrm-dev`
    * Qt 6 (Recommended): `qt6-base-dev qt6-declarative-dev libqt6svg6-dev qt6-wayland qml6-module-qtquick-controls qml6-module-qtquick-templates qml6-module-qtquick-layouts qml6-module-qtqml-workerscript qml6-module-qtquick-window qml6-module-qtquick`
    * Qt 5: `qtbase5-dev qt5-qmake qtdeclarative5-dev qtquickcontrols2-5-dev qml-module-qtquick-controls2 qml-module-qtquick-layouts qml-module-qtquick-window2 qml-module-qtquick2 qtwayland5`
  * RedHat/Fedora (RPM Fusion repo required):
    * Base Requirements: `openssl-devel SDL2-devel SDL2_ttf-devel ffmpeg-devel libva-devel libvdpau-devel opus-devel pulseaudio-libs-devel alsa-lib-devel libdrm-devel`
    * Qt 6 (Recommended): `qt6-qtsvg-devel qt6-qtdeclarative-devel`
    * Qt 5: `qt5-qtsvg-devel qt5-qtquickcontrols2-devel`
* Building the Vulkan renderer requires a `libplacebo-dev`/`libplacebo-devel` version of at least v7.349.0 and FFmpeg 6.1 or later.

### Steam Link Build Requirements
* [Steam Link SDK](https://github.com/ValveSoftware/steamlink-sdk) cloned on your build system
* STEAMLINK_SDK_PATH environment variable set to the Steam Link SDK path

**Steam Link Hardware Limitations**  
Moonlight builds for Steam Link are subject to hardware limitations of the Steam Link device:
* Maximum resolution: **1080p (1920x1080)**
* Maximum framerate: **60 FPS**
* Maximum video bitrate: **40 Mbps**
* **HDR streaming is not supported** on the original hardware

### Docker containers
If you want to use Docker for building, look at [this repo](https://github.com/cgutman/moonlight-packaging) containing canonical containers
for different architectures, which handle building deps and extra linking for you.

### Build Setup Steps
1. Install the latest Qt SDK (and optionally, the Qt Creator IDE) from https://www.qt.io/download
    * You can install Qt via Homebrew on macOS, but you will need to use `brew install qt --with-debug` to be able to create debug builds of Moonlight.
    * You may also use your Linux distro's package manager for the Qt SDK as long as the packages are Qt 5.12 or later.
    * This step is not required for building on Steam Link, because the Steam Link SDK includes Qt 5.14.
2. Download submodules and dependencies
    * Run `git submodule update --init --recursive` from the Porta repository root, including the shared client library dependencies.
    * On Windows and macOS, you must also run `setup-deps.ps1` (Windows) or `setup-deps.py` (macOS).
    * Perform these steps each time you pull new changes from the Git repository.
3. Open the project in Qt Creator or build from qmake on the command line.
    * To build a binary for use on non-development machines, use the scripts in the `scripts` folder.
        * For Windows builds, use `scripts\build-arch.bat` and `scripts\generate-bundle.bat`. Execute these scripts from the root of the repository within a Qt command prompt. Ensure  7-Zip binary directory is on your `%PATH%`.
        * For macOS builds, use `scripts/generate-dmg.sh`. Execute this script from the root of the repository and ensure Qt's `bin` folder is in your `$PATH`.
        * For Steam Link builds, run `scripts/build-steamlink-app.sh` from the root of the repository.
    * To build from the command line for development use on macOS or Linux, run `qmake6 moonlight-qt.pro` then `make debug` or `make release`.
        * The final binary will be placed in `app/moonlight`.
    * To create an embedded build for a single-purpose device, use `qmake6 "CONFIG+=embedded" moonlight-qt.pro` and build normally.
        * This build will lack windowed mode, Discord/Help links, and other features that don't make sense on an embedded device.
        * For platforms with poor GPU performance, add `"CONFIG+=gpuslow"` to prefer direct KMSDRM rendering over GL/Vulkan renderers. Direct KMSDRM rendering can use dedicated YUV/RGB conversion and scaling hardware rather than slower GPU shaders for these operations.

## Contribute
1. Fork us
2. Write code
3. Send Pull Requests

Check out our [website](https://moonlight-stream.org) for project links and information.
