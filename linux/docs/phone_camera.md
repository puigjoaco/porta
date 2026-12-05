# Phone camera

The companion Porta clients forward their camera to the Linux host as **Porta
Camera**. Camera and microphone are enabled by default for each connection;
permission is still required and the client can turn either off. Images are not
mirrored; meeting apps may mirror their own self-view.

## Dependencies and setup

The combined Porta package depends on `ffmpeg`, `v4l2loopback-utils (>= 0.15.3)`
and `linux-modules-v4l2loopback-generic | v4l2loopback-dkms (>= 0.15.3)`.
These package names are present in Ubuntu 26.04 (Resolute). The signed generic
module is preferred. Other kernels may need matching headers, DKMS compilation
and Secure Boot MOK enrollment. The desktop client's camera portal also requires
`xdg-desktop-portal` and `xdg-desktop-portal-kde` on the supported Plasma desktop.

After the user enables hosting, its privileged `ExecStartPre` runs plain
`modprobe v4l2loopback` and uses the 0.15.3 control-device ADD ioctl with automatic
numbering, label **Porta Camera** and exclusive capabilities. Provisioning never
runs during package installation. It keeps `/dev/v4l2loopback` root-only and
uses normal `root:video` permissions for video nodes; the service already has
video group access. It does not change global modprobe options, unload modules,
remove devices or relabel any existing camera.

A root-owned `/run/porta-camera/device.json` binds the chosen number to its
sysfs lifetime and device identity. A root-only lock serializes concurrent starts.
The same verified device survives host restarts until reboot. A stale manifest
causes allocation of a new free number, leaving the old/foreign node alone.
Missing module/control support, ioctl failure or missing `/usr/bin/ffmpeg`
produces a camera error while desktop streaming and the microphone continue.
`porta-hostctl status --json` reports `camera_ready` and `camera_error`; readiness
means the receiver's prerequisites are accessible, not that frames are arriving.
Discovery refreshes every second outside RTSP/control callbacks and can recover
when the device or ffmpeg appears later. Provisioning failures require fixing the
reported cause and restarting hosting to retry the privileged operation.

With exclusive capabilities, apps discover CAPTURE support once the client
starts producing frames. Start the camera before selecting Porta Camera in an
app. Non-Porta Sunshine builds retain exact-label **Sunshine Camera** discovery
and require their existing administrator-provisioned device; they do not invoke
Porta provisioning.

### Retiring the torre's personal camera later

Porta leaves `/dev/video42` **Sunshine Camera** and
`/etc/modprobe.d/sunshine-camera.conf` untouched, and creates its own device beside
it. After verifying Porta in a separate maintenance window, manually remove the
personal v4l2loopback options from that file (or remove the file if it contains
only that personal setup). Also remove the personal boot-load entry in
`/etc/modules-load.d/sunshine-camera.conf`, if present and no longer needed by
another application. Retire any personal setup-camera invocation separately.
Reboot during that maintenance window; do not unload a module in use by other
cameras. Never remove Galaxy Book's Samsung Intel Camera configuration as part
of this migration.

## Negotiation and encrypted transport

Ready Linux hosts advertise the exact SDP line `a=x-ss-camera.version:1` in DESCRIBE.
The client requires that exact version, a Sunshine peer and negotiated control-v2
AES-GCM encryption. Legacy/official peers receive no camera data. The host drops
cleartext camera packets. No additional port is used; the only host-to-client
message is the optional capture demand below.

Each type **0x5506** control payload has this 24-byte header, followed by at most
**768** Annex-B H.264 bytes. All integers are little endian.

| Offset | Bytes | Meaning |
| --- | --- | --- |
| 0 | 1 | Version, exactly 1 |
| 1 | 1 | Flags: bit 0 = IDR with SPS/PPS; bit 1 = stop; other bits zero |
| 2 | 2 | Clockwise rotation to upright: 0, 90, 180 or 270 |
| 4 | 4 | Reserved, zero |
| 8 | 4 | Frame sequence modulo 2^32; stop consumes a sequence |
| 12 | 2 | Chunk index, starting at zero |
| 14 | 2 | Chunk count, 1–512 for data; zero for stop |
| 16 | 8 | Capture timestamp in microseconds on the sender clock |
| 24 | 1–768 | Compressed data; absent for stop |

Nonfinal chunks contain exactly 768 bytes. Stop has flags=2, index=count=0 and
exactly 24 bytes. The frame limit is 384 KiB. Channel **0x06** is within the
existing 0x30-channel allocation. Messages use UNSEQUENCED and
UNRELIABLE_FRAGMENT, never reliable fragmentation. With encryption overhead,
768-byte data chunks fit the 900-byte ENet MTU and the 1100-byte encrypted-control
scratch buffer. A runtime bound guards the encrypted send path, including Release
builds.

## Capture demand v1

A host with a ready microphone or camera also advertises `a=x-ss-capture.demand:1`.
A client that supports it answers with the ANNOUNCE attribute
`x-ss-capture.demand=1`; only then may the host send type **0x5509**: reliable,
encrypted control, body `[1, kind, wanted, 0]` with kind 0 = microphone and
1 = camera. Old clients and old hosts never see or send it and keep streaming
continuously.

The host pauses a capture while no application consumes it and resumes it as soon
as one does. Microphone consumers are PipeWire links that run the
`porta_microphone` node (stream state STREAMING). Camera consumers are capture
readers of the loopback device, reported by v4l2loopback's client-usage event
(`V4L2_EVENT_PRIVATE_START + 0x08E00001`). Resume is immediate; pause waits a
3-second hangover after the last consumer leaves. Every re-arm (first data after
creation or after a client STOP) re-sends the current state; stale reordered
packets never change it. A camera pause is held until the device reports CAPTURE
capabilities (a writer streams), so apps can always discover it; data that keeps
arriving while paused repeats the pause at most once a second. If reader events
stop, the host resumes the camera. While a client is armed the control loop polls
every 10 ms instead of 150 ms.

The client keeps capturing and encoding; only transport is gated, in common-c.
A paused microphone sends one STOP (the host releases its jitter buffer) and then
nothing; on resume, frames are held until the sender has reset its Opus encoder,
and later audio carries a new 6-bit codec epoch in microphone flag bits 2–7. A
newer epoch restarts the host's jitter buffer and decoder exactly as a STOP does,
so both sides stay in step even when that STOP was lost or never sent; older-epoch
frames are dropped. The epoch stays 0 unless capture demand resumed the client. A paused camera drops chunks silently;
on resume the sender is asked for an IDR and chunks are held until its first chunk.
An explicit STOP always passes and re-arms the client so the host sees new data.
While the camera is paused, the host keeps a local 5 fps black writer on the
device so apps can still discover it with exclusive capabilities; the first IDR
replaces it. Bitrate, resolution, frame rate and GOP are unchanged.

## Capture, loss and lifecycle

Camera2 feeds a MediaCodec surface at 1280×720, targeting 30 fps and 2 Mbps H.264,
with one-second IDRs, no B-frames where supported and optional low-latency codec
support. The client normalizes AVCC/Annex-B output and includes SPS/PPS before each
IDR. It drops late frames or the rest of a frame after send failure, requests an
IDR, and suppresses dependent frames until that IDR. It never queues a backlog of
encoded frames.

Each host session owns a bounded reassembler and a three-frame worker queue.
Chunks can arrive out of order within one frame. An incomplete frame, missing
sequence, inconsistent metadata or queue overflow freezes the last good image;
dependent frames are discarded until a complete IDR. Old sequences, duplicate
chunks and replayed stops are rejected. One session owns the webcam at a time.
There is no decode, blocking pipe write or video-device I/O in ENet callbacks.

The worker starts `/usr/bin/ffmpeg` with a low-delay, single-threaded H.264 decoder
and a 32-byte probe. It rotates upright, scales and center-crops to fixed
1280×720 YUV420P, then writes to v4l2loopback. It restarts on rotation changes at
an IDR. The `nobuffer` demux option is deliberately omitted: it can discard the
initial probed IDR and delay startup for a full GOP. Pipe writes, frame storage,
queue length and child shutdown waits are bounded.

Camera permission uses a history-retaining activity because Game is noHistory.
Pausing, PiP, backgrounding, stream rotation reconnect and disconnect stop/join
capture before native teardown. Client settings determine capture in a new
stream; a missing setting defaults on. Rotation metadata updates while capturing.
A denied permission or capture error turns the toggle off with a retry message.

Off, a one-second input timeout and session teardown close the decoder, write
three black frames, release the device and reap owned children. Closing Sunshine's
CLOEXEC input pipe on host exit also gives the decoder EOF. The provisioner also
sets the owned loopback's driver timeout to two seconds,
which switches to its zero-filled null image after an abrupt producer failure.
The displayed null-image color depends on the pixel format; it is not a guarantee
of a correctly encoded black YUV frame. Explicit black generation remains best
effort. Unavailable devices drop
camera data until a refreshed cache permits recovery at a new IDR. RTSP only
advertises camera v1 while cached prerequisites are ready. The unprivileged
receiver never changes module configuration.

## Verification

Unit tests cover framing bounds, replay/stop/wrap behavior, reassembly and
IDR-only recovery. Common-c has opt-in `BUILD_CAMERA_TESTS` Release tests. Android
JVM tests cover framing, codec normalization, orientation and capture gates.

From a scratch directory, run the host tests built in `cmake-build-kwin`:

```sh
/path/to/test_sunshine --gtest_filter='Camera.*:Microphone.*'
SUNSHINE_TEST_CAMERA_DEVICE=/dev/videoN SUNSHINE_TEST_CAMERA_OWNED=1 /path/to/test_sunshine --gtest_filter='CameraIntegration.*'
```

Run `python3 tests/unit/platform/linux/test_porta_camera.py` for fake
command/ioctl tests (missing module, dynamic numbering, repeat/concurrent starts,
stale ownership, foreign cameras, missing ffmpeg and timeout-control failure).
No module or device is created by these unit tests.

The opt-in integration test requires an explicitly disposable, test-owned
loopback device. In an expendable VM, an operator must create that device first,
then pass its exact path and ownership acknowledgement above. The test bypasses
production lookup only in the test binary; it never searches a personal camera,
loads/unloads a module or creates/removes a device. Do not point it at video42,
Samsung Intel Camera, an active Porta device or any other personal node. It generates an
asymmetric synthetic 720p H.264 clip using system ffmpeg, sends the real chunk
format through the receiver, captures the device through ffmpeg, and verifies
size, 0°/90° orientation, freeze after a lost chunk, IDR recovery, latency and
process cleanup. It never opens a camera or desktop window.

On a physical phone, verify permission grant/denial and retry; toggle on/off;
front/back selection; portrait/landscape upright images; Meet/browser/OBS capture;
background/PiP stop/resume; rotation reconnect and disconnect. Physical camera
quality, OEM codec behavior and meeting-app discovery require that manual check.
