# Moonlight Android

[![AppVeyor Build Status](https://ci.appveyor.com/api/projects/status/232a8tadrrn8jv0k/branch/master?svg=true)](https://ci.appveyor.com/project/cgutman/moonlight-android/branch/master)
[![Translation Status](https://hosted.weblate.org/widgets/moonlight/-/moonlight-android/svg-badge.svg)](https://hosted.weblate.org/projects/moonlight/moonlight-android/)

[Moonlight for Android](https://moonlight-stream.org) is an open source client for NVIDIA GameStream and [Sunshine](https://github.com/LizardByte/Sunshine).

Moonlight for Android will allow you to stream your full collection of games from your Windows PC to your Android device,
whether in your own home or over the internet.

Moonlight also has a [PC client](https://github.com/moonlight-stream/moonlight-qt) and [iOS/tvOS client](https://github.com/moonlight-stream/moonlight-ios).

You can follow development on our [Discord server](https://moonlight-stream.org/discord) and help translate Moonlight into your language on [Weblate](https://hosted.weblate.org/projects/moonlight/moonlight-android/).

## Downloads
* [Google Play Store](https://play.google.com/store/apps/details?id=com.limelight)
* [Amazon App Store](https://www.amazon.com/gp/product/B00JK4MFN2)
* [F-Droid](https://f-droid.org/packages/com.limelight)
* [APK](https://github.com/moonlight-stream/moonlight-android/releases)

## Building
* Install Android Studio and the Android NDK
* Run `git submodule update --init --recursive` from the Porta repository root.
* Set `ANDROID_HOME` to your Android SDK directory (the pinned NDK version is in `app/build.gradle`).
* Build from `android/` using Android Studio or Gradle; see the Porta signing instructions below.

## Authors

* [Cameron Gutman](https://github.com/cgutman)  
* [Diego Waxemberg](https://github.com/dwaxemberg)  
* [Aaron Neyer](https://github.com/Aaronneyer)  
* [Andrew Hennessy](https://github.com/yetanothername)

Moonlight is the work of students at [Case Western](http://case.edu) and was
started as a project at [MHacks](http://mhacks.org).

## Native desktop fork

Porta supports one pairing only: this Android app as the client and a Linux (KDE Plasma)
Sunshine fork as the host. Other platforms may come later.

The `nonRootDebug` build installs beside upstream as `app.porta`, labeled
**Porta**. Select a **Native fullscreen** resolution to follow device
orientation at native panel pixels. Fixed resolutions retain upstream behavior;
Android's rotation lock is respected. Landscape/portrait changes are debounced
for 250 ms. Hosts advertising `a=x-ss-resize.version:1` resize within the existing
encrypted session; microphone and camera capture keep running. The decoder reads
H.264/HEVC SPS or AV1 sequence headers and restarts at the new size before queuing
the key frame. A rejection, decoder failure, or missing result after four seconds
uses the existing stream reconnect path. Older hosts use that reconnect path as
before. No host-app quit request is sent. A compatible Sunshine host can retain
its virtual display during the brief reconnect.

Both `/launch` and `/resume` carry the optional HTTPS query parameter
`virtualDisplayScale`, derived from Android logical density (`densityDpi / 240`)
and rounded to a 25% step in the 100–400% range. A 600 dpi device therefore uses
250%, retaining a 576×1248 logical desktop at 1440×3120 physical pixels.
**Desktop scale** in streaming settings offers **Auto** (the default) or an
explicit 100–400% override in 25% steps, applied on the next connection.
Compatible Sunshine uses it only
for the current virtual output; other hosts ignore it. No native library or
moonlight-common-c changes are needed.

Build and focused checks (Android SDK 37 / NDK version from `app/build.gradle`):

```sh
./gradlew testNonRootDebugUnitTest assembleNonRootDebug lintNonRootDebug --no-daemon
```

APK: `app/build/outputs/apk/nonRoot/debug/app-nonRoot-debug.apk`.
The JVM tests cover density rounding, native portrait/landscape dimensions, and
axis-change reconnect policy. Real-device rotation and teardown timing require
a paired device and a live host check.

In **Trackpad** + **Remote desktop mouse mode**, finger motion uses fullscreen
view pixels on both axes before Moonlight converts it into absolute packets.
This gives equal visual motion in portrait and landscape and bypasses host mouse
acceleration. Host desktop scale is applied by Sunshine, not a second time here.
Game-mode mouse input and two-finger scroll sensitivity retain upstream behavior.

For a live measurement, first obtain a confirmed hands-off window and install
the APK on the paired phone. Open the stream manually, then run
`tools/check-trackpad.py --serial <phone-ip>:<port> --width 1440 --height 3120 --scale 2.5 --hands-off-confirmed`.
Use the current port from `~/Android/Sdk/platform-tools/adb mdns services`.
The script uses only that ADB binary and the selected device. It sends 100px horizontal, vertical and diagonal swipes at two speeds,
reads `workspace.cursorPos`, and expects 40 logical pixels per axis at scale 2.5.
Reconnect manually in landscape and repeat with width/height swapped. Repeat at
scale 1, expecting 100 logical pixels. Keep the cursor away from desktop edges.
Then manually check one/two-finger taps, drag, two-finger scroll and direct-touch
tap placement. The script does not measure visual latency, cursor rendering or
absolute-touch taps.

## Porta monorepo build and signing

Clone Porta recursively and run Gradle from `android/`. Both clients use the
shared `../common/moonlight-common-c` source through the existing native path's
relative symlink. The root `.gitmodules` manages its upstream dependencies.

The validated development APK is built with JDK 17, Android SDK 37 and NDK
29.0.14206865 (see `app/build.gradle`):

```sh
ANDROID_HOME="$HOME/Android/Sdk" ./gradlew assembleNonRootDebug --no-daemon --max-workers=6
```

If installed, wrap this finite build with `heavy`. The result is
`app/build/outputs/apk/nonRoot/debug/app-nonRoot-debug.apk` with application ID
`app.porta`. Gradle's debug configuration uses `$HOME/.android/debug.keystore`.
Keep that existing keystore to update previously installed development builds;
recreating it produces a different signing identity. Do not commit the keystore
or passwords. Check both APKs with the SDK's `apksigner verify --print-certs`
and compare their signer SHA-256 digests before installing an update. Release
signing is separate and is not configured by this development build.

## Background sessions and touch gestures

Home, Recents, another app and screen-off retain the current session. A silent
connected-device foreground service and partial wake lock keep its transport
alive until Disconnect/Back, task removal, or a connection failure. There is no
background timeout. When Android destroys the display surface, only the video
decoder is stopped and released; packets are drained without decoding. Returning
creates a fresh decoder and requests an IDR in the existing session. Microphone
and camera capture stop on pause, and playback is muted until resume.

The default Trackpad + Remote desktop mouse mode waits for Android's double-tap
timeout after a tap is released before sending a single left click (normally
300 ms). A second tap within that time and Android's density-scaled double-tap
slop keeps both clicks pending: releasing it within 250 ms sends a double click;
holding it for 250 ms or moving beyond Android's touch slop starts a left drag
without a preceding click. A stationary first touch held for 600 ms sends a
right click at the cursor. Lifting the last finger releases a drag. Extra fingers
are ignored during a drag; lifting the controlling finger hands it to another
finger without moving the cursor. Two-finger right clicks, scrolling and normal
pointer momentum remain available. Another finger arriving before a pending
single click is decided flushes that click before starting the new gesture.
Direct touch uses the same tap decisions at the first tap's position and retains
its direct drag on movement. Game mouse mode uses the same gestures with its
existing relative mouse sensitivity.
