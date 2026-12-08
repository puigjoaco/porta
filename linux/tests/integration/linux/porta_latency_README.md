# Porta single-clock latency probe

`porta_latency_probe.py` runs a disposable Sunshine host and Moonlight client in
separate headless KWin/DBus/XDG sessions. It never controls the installed host
service. Use it from Torre, where both modified binaries are built. SSH aliases
`msi` and `galaxybook` must already work noninteractively.

Build the host with `~/.local/bin/heavy cmake --build cmake-build-kwin --target sunshine -j6`.
For a disposable build without installation, configure `SUNSHINE_ASSETS_DIR` to
the absolute `build-directory/assets` path, under your chosen scratch
`CMAKE_INSTALL_PREFIX`. Otherwise missing OpenGL shaders can make NVENC fail
and silently fall back to software. The probe rejects host encoder fallback.
Build moonlight-qt with qmake6 and `~/.local/bin/heavy make -j6`; the default binary
path is `~/.cache/porta/latency-client/app/porta` (build `desktop/moonlight-qt.pro` with qmake6 in `~/.cache/porta/latency-client`). Override `--host-binary` and
`--client-binary` if necessary. Registering `streaming/latencyprobe.h` in the qmake
project ensures all three users rebuild together. Python3 with python3-dbus,
KWin, kscreen-doctor, PipeWire and WirePlumber are required on both nodes. The
scene is automatically built on Torre using heavy, libwayland-client and the
installed xdg-shell protocol, before starting either measurement node.
Hybrid Intel/NVIDIA nodes additionally require bubblewrap. KWin's virtual
backend otherwise picks an arbitrary DRM device and can expose NVIDIA to libva,
causing SDL/software fallback. The harness gives only the temporary compositor
an unprivileged mount namespace exposing Intel's existing device nodes; it does
not change node permissions, system GPU configuration, or the real desktop.
This applies to VAAPI hosts and private clients; Torre's NVENC host compositor
keeps its normal GPU selection. The progress log records the selected nodes.

Example commands, run from the porta `linux/` directory (LAN addresses are examples from
2026-12-01; check them before running):

```sh
python3 tests/integration/linux/porta_latency_probe.py --host torre --client galaxybook --address 192.168.4.27 --codec av1 --fps 120 --bitrate 80000 --output /absolute/new/result-directory
python3 tests/integration/linux/porta_latency_probe.py --host torre --client msi --address 192.168.4.27 --codec hevc --fps 120 --width 1920 --height 1080 --bitrate 30000 --output /absolute/new/result-directory
python3 tests/integration/linux/porta_latency_probe.py --host msi --client torre --address 192.168.7.172 --encoder vaapi --codec hevc --fps 120 --width 2560 --height 1440 --bitrate 60000 --output /absolute/new/result-directory
python3 tests/integration/linux/porta_latency_probe.py --host galaxybook --client torre --address 192.168.6.201 --encoder vaapi --av1-host --codec hevc --fps 120 --width 2560 --height 1440 --bitrate 60000 --output /absolute/new/result-directory
```

`--events 600` (default) interleaves 200 keyboard, 200 click and 200 move events.
`--fps` accepts 60/120; `--codec` accepts h264/hevc/av1. Explicitly supply bitrate:
the real automatic client default rounds its resolution/FPS formula to 10 Mbps,
whereas the CLI's omitted-bitrate behavior uses the unrounded upstream formula.
For the native client sizes above the automatic defaults are Galaxy 50/80 Mbps,
MSI 20/30 Mbps, Torre 40/60 Mbps at 60/120 FPS, 8-bit 4:2:0.
The tested Intel VAAPI stacks on MSI and Torre do not expose AV1 decoding.
Torre→Galaxy supports all three codecs; the other requested pairs use HEVC/H.264
for this required VAAPI→EGL client path. The harness rejects codec fallback.

Base port 48989 is deliberately different from the installed service's 47989.
HTTP/HTTPS/RTSP use base, base−5 and base+21; Web UI stays on loopback base+1;
video/control/audio use base+9/+10/+11. The test host binds its streaming
listeners to `--address`; UPnP is disabled. No firewall or route is changed.
Do not run two experiments on the same host/base port. All node PIDs, working
directories and selected ports appear in progress output. The harness stops its
children and process groups, removes its temporary runtime/config/credentials,
copies artifacts back and deletes the task-owned remote copies after every run.
It requires a **new** result directory to prevent overwriting evidence.

## What the timestamps mean

Client opt-in is `PORTA_LATENCY_PROBE=/absolute/events.csv`. When unset there is
no probe singleton, worker, input, metadata allocation, readback or CSV writing;
only cached disabled checks remain in the three hooks. A dedicated worker waits
10 seconds, performs one excluded focus click and sends F8, left-button presses,
and alternating absolute-pointer positions through the normal common-c input
APIs. Warmup begins after the first actual source marker is rendered; slow host
initialization does not consume it. Source readiness has a separate 60-second
timeout. Gaps are seeded random 83–197 ms, independent of frame production, with
only one outstanding event. Timestamping begins immediately before the input API.
This measures the transport/application response, excluding local SDL/hardware
device acquisition. Click timing uses button-down, not the release workaround.

The raw Wayland scene commits a 32-band marker: 16-bit magic plus 16-bit event
sequence. Every event is independently logged on the **host** monotonic clock,
including timestamps immediately before/after `wl_surface_commit()`. The client
reads one scanline of the video viewport after the video draw and before overlays
or swap, samples the bands and accepts only the exact outstanding event ID.
The scanline is approximately 8–12 KB; it synchronizes actual GPU completion.
It is more robust than a one-pixel toggle in the presence of startup/focus effects.

All client timestamps use **one** `LiGetMicroseconds()` clock. Decode completion
is avcodec's frame-return milestone; VAAPI can still defer GPU work until export
or GL synchronization. The primary endpoint is the readback return before swap:
**input to GPU-render-complete**, not physical input-to-photon. Swap return is
recorded separately and is not proof of compositor presentation or scanout.

The harness refuses failed markers, timeouts, codec fallback, software/non-EGL
rendering, mismatched resolution/FPS, wrong host event order, or nonmonotonic
stage data. A host producer timestamp that precedes the marker's actual commit
is separately recorded under `unusable_host_origin_events` and excluded from
capture-origin distributions. Frame-ID-linked encode/send/residual stages and
the exact-marker client E2E sample remain valid. Empty CSV fields mean a missing
or unusable stage, not zero latency. Capture-stage tails are conditional on usable
provenance and can be biased by these exclusions. Such inconsistencies were observed
on a few frames and are not fixed by this probe. A pointer restoration event after the last
response may appear during teardown; it is explicitly counted and ignored only
after proving on the host clock that it followed that response's send completion.
Both host and private client output rates are explicitly set/verified.

Artifacts include `client/events.csv`, `host-stages.csv`, `summary.json`, negotiated
client/session logs, private output configuration and the raw host trace. Host
frame IDs join the response to the existing dequeue→capture→convert→encode→send
trace. `host-stages.csv` contains **host-clock timestamps only**. Never subtract
host and client epochs. No NTP/PTP synchronization is assumed. Percentiles use
nearest rank; n is included for every stage. Do not sum percentile columns.
`observed_frame_index_fps` estimates the host's encoded-frame rate from response
frame-number growth over the client receive-clock interval. It is not physical
display FPS, and does not prove every intervening frame was rendered. Session
decoded/rendered/drop counts are retained alongside the requested FPS.
`combined_transport_dispatch_residual` subtracts elapsed host processing duration
from elapsed client send→first-packet duration. It combines both network legs,
input transport/dispatch and untraced work; it is not one-way network latency.
Using last-send instead of first-send understates it by up to the packetize/send
duration of that frame. Frames without a host trace remain in the E2E population
and are excluded only from host stage/residual samples, with their actual n shown.

## Controls and limitations

Add `--control-seconds 25` for passive playback with the probe unset; add
`--control-readback` for the same passive scene with probe metadata/readback on.
Alternate these to estimate net overhead using the session's render/queue/decode
summaries. Per-event `read_us` also measures synchronous scanline/readback cost,
including GPU waits that normal rendering might charge elsewhere. These controls
do not calibrate away physical presentation. They do not include per-event CSV
flush cost, which happens after the event's timestamps. Never build during a run.

Microphone/camera are disabled in the private client settings, and audio has no
real device in the private runtime. This avoids accessing the user's devices and
makes this a video/input baseline, not a concurrent media stress test. The host's
test-only `SUNSHINE_LATENCY_PROBE_INPUT=1` is accepted only with a
`/porta-probe-` runtime: KWin receives normal input, while the HID fallback is an
in-memory fake, so failure cannot inject into the real kernel seat. Installed
service priority limits are not inherited by these ordinary user processes.

The version-2 scene initializes SHM backgrounds during warmup, then updates only
the marker/corner and commits immediately per input; its own drawing cost is
separately measured. Full-repaint version-1 runs are preflight evidence and must
not be pooled with the version-2 baseline. Both compositors and GPUs share resources with the
active real desktops. Record ambient load, codec, backend, native resolution,
route and revisions; repeat alternating trials before choosing an optimization.

Focused analysis regressions: `python3 tests/integration/linux/test_porta_latency_probe.py`.
They verify distinct encoded frames sharing a capture origin, invariance to an
arbitrary host clock epoch shift, isolation of stale host capture timestamps,
and rejection of wrong markers, codec fallback and truncated trials.

## Picture-quality experiments

The harness checks `porta-hostctl status --json` on the selected host under the
caller's flock before starting private nodes. An installed host with any real
client defers the run. Every node disables core dumps and uses a private D-Bus
configuration with no service activation directories or includes.

`--nvenc-preset 1..7`, `--nvenc-spatial-aq`, and `--nvenc-twopass
disabled|quarter_res|full_res` vary only the disposable host. Defaults match the
latency baseline: P1, AQ off, single pass. `--yuv444` requests hardware 4:4:4;
the analyzer rejects negotiation of 4:2:0 instead. Unsupported profiles never
count as quality or latency evidence.

`porta_quality_probe.py generate` creates a raw BGRA desktop source with small
coloured text, a scrolling document, a moving window and a panning photograph.
It requires Pillow and NumPy; the photograph path is explicit. Pass that file
as `--quality-source /absolute/source.bgra` for both latency and quality trials.
The scene is continuous motion at the private compositor cadence. Its separate
visual frame ID allows exact source reconstruction, independently tested
against the C scene implementation.

For **separate passive quality trials only**, compile the private client app
with `DEFINES+=PORTA_QUALITY_PROBE` and pass `--quality-capture
--control-seconds 22`. Re-run qmake in the **app build subdirectory**, and force
recompilation of `ffmpeg.cpp` and `eglvid.cpp` if reusing objects: qmake's existing
subproject makefiles and make's timestamps do not track changed compiler flags.
The capture and byte recording hooks are absent from a normal production build.
Captures are full client GL video draws before overlays/swap, not host images.
The probe forbids captures during an event latency trial because PNG readback
and encoding perturb frame pacing. Eight PNGs are required for a valid capture.

Run `porta_quality_probe.py analyze --source /absolute/source.bgra --trial
/absolute/trial-directory` with the same source. It saves same-region source
and decoded PNG crops, RGB PSNR/SSIM, minimum-channel RGB XPSNR and chroma-edge
RMSE. Source edges exceed a six-level Cb/Cr neighbour difference; lower RMSE
means better preservation of coloured text edges. The two probe marker bands
are excluded. All quality metrics compare each decoded frame with the exact
source ID rather than assuming clocks or capture times match.

`video-statistics.json` retains steady-state host encode percentiles and received
compressed payload Mbps after ten seconds of warmup. Payload bitrate excludes
UDP/FEC/audio overhead. It requires the private client compile flag for the byte
CSV; normal builds leave bitrate absent. Event latency runs have no PNG capture.
Use the event runs' network/pacer drops, not the intentionally disruptive quality
capture runs' counters. The client does not expose a separate late-frame count.

Quality source regressions: `python3 tests/integration/linux/test_porta_quality_probe.py`
(with Pillow/NumPy installed).

The delayed-start regression uses fake input functions and no window. From the
repository root, compile `desktop/tests/latencyprobe_startup_test.cpp` with
`-std=c++17 -pthread -Icommon/moonlight-common-c/src`, the flags from
`pkg-config --cflags --libs sdl2 libavutil`, and an output path in scratch. Run it
with core dumps disabled. It takes 23 seconds: no inputs are sent before the
first marker or during the ten-second warmup. Run builds under heavy between
probe trials, never during measurements.

## Deferred Galaxy picture/latency study

`porta_galaxy_study.py` is a finite 48-hour supervisor for the 2026-12-08
Galaxy comparison. Its default scratch root is
`~/.cache/agent-scratch/porta/quality-20261208/galaxy`. It reuses the phase-1
private host/client builds and Galaxy-sized source in the parent directory;
rebuild the scene with `heavy` before launch. Every measurement holds
`~/.cache/porta/latency-probe.lock`; build jobs must take that lock too.

Run it as a transient user unit with `LimitCORE=0`, `TimeoutStopSec=130`,
`RuntimeMaxSec=173100`, `StandardOutput=append:<absolute log path>` and
`StandardError=inherit`. Run `python3 <absolute path>/porta_galaxy_study.py`
inside that unit. Set `PORTA_STUDY_UNIT` to the unit name for the resource ledger.
`systemctl --user stop <unit>` stops it. Re-running with the same `--root`
resumes completed arms and preserves the original deadline. Never run two
supervisors against the same root. `state.json` is atomically replaced and owns
all trial paths, attempts, event history and the deadline. No service, config,
pairing or network changes are made to installed Porta.

Eligibility requires SSH to the target, empty installed-host client lists on
the tower/target/reachable MSI, AC power, an open lid, and **both** logind
`LockedHint` and Plasma's `org.freedesktop.ScreenSaver.GetActive()`. On the
verified Plasma 6.6.7 Wayland stack, logind idle time stays zero and ScreenSaver
idle time is unsupported. Neither idle value is used. The read-only
`porta_study_guard.py` obtains the existing Plasma bus from the user's
plasmashell process environment; it launches no GUI. Missing state fails closed.

During a trial a separate thread checks the tower every two seconds; remote
checks every ten seconds cannot delay it. A real client or unknown tower state
terminates the **owned probe leader**, whose finally block stops its private
nodes and copies artifacts. The attempt is invalid, then eligibility is checked
again. Each cell gets at most two retries total across its event arms and passive
capture. The optional `--smoke --root <separate scratch directory>` waits up to
30 minutes for MSI eligibility, then runs one HEVC 1080p120 pair of 30 events per
arm with the same lock, watchdog, inhibitor and cleanup.

The guard holds PowerDevil `AddInhibition(InterruptSession=1)` only during a
trial. It waits through PowerDevil's five-second registration delay and verifies
its own active `sleep` policy entry. This API is **not** a logind sleep blocker.
PowerDevil 6.6.7's idle suspend checks that policy, while lid-button and manual
suspend actions are explicit and bypass it (`powerdevilaction.cpp`,
`handlebuttonevents.cpp`, `suspendsession.cpp` at the upstream v6.6.7 tag).
A different PowerDevil version fails eligibility until its behaviour is checked.
The lease releases on pipe EOF or explicit release, and expires after 480 seconds;
no lid or suspend operation is used as a test. No screen/lock inhibition is taken.

Order: HEVC 4:2:0 at 80 Mbps; HEVC 4:4:4 at 80, 110, 150 Mbps; AV1 4:2:0
at 50, 110, 150 Mbps; AV1 at 80 Mbps with P2, AQ, quarter-resolution and
full-resolution two-pass; lastly three MSI explicit/compiled-default pairs.
Baseline A is AV1 4:2:0 80 Mbps P1/AQ off/single pass, 2880×1800@120.
The first seven candidates have three pairs of 600 events per arm. The last
four have one screening pair, then two more if that pair meets the rule.
Pairs reverse order every second round. Each setting has one separate passive
eight-PNG capture, plus a shared baseline capture. The 110/150 Mbps HEVC 4:4:4
cells are skipped unless the 80 Mbps cell proves NVENC encoding, exact 4:4:4
negotiation and VAAPI→EGL decoding. Codec/software fallback is invalid evidence.

A candidate qualifies with three valid pairs when every input's median paired
Δp50 is ≤+0.3 ms, Δp95/Δp99 are ≤0 and neither received-frame-normalized network
nor pacer drop rate increases (the phase-1 rule). The runner writes
`report-galaxy.md`, `completion.json`, per-trial logs, raw summaries, all quality
metrics/crops and tower/Galaxy coredump listings since launch. An offline Galaxy
at final collection is explicitly recorded. `finished_with_gaps` means required
trials failed; missing values never count as a pass.

Each node watches its parent's pipe and has a finite lifetime. Runtime ownership
is recorded in `runtime-ownership.json`; the copied artifacts live under the
study root. Both role directories **and their empty token parent** are removed
after copying, fixing the previous empty-parent leak. Cleanup failure never
prevents cleanup of the other node. A disconnected remote keeps its exact
ownership manifest in `cleanup-pending.json`; the supervisor reconnects, verifies
the node's PID/output path, copies the artifacts and removes only that runtime
before resuming. Remote node lifetimes are capped at 420 seconds even after SSH
loss. Old trials outside this study are never removed.

Safety/state regressions (no SSH or GUI):
`python3 tests/integration/linux/test_porta_galaxy_study.py`.
