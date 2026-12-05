# Phone microphone extension

Linux builds with PipeWire capture support advertise both
`a=x-ss-microphone.version:1` and `a=x-ss-microphone.version:2` in RTSP DESCRIBE.
New clients choose the highest supported exact attribute; legacy clients still
find version 1. New clients fall back to version 1 with old hosts. Without either
attribute, microphone forwarding is unavailable. Control-v2 AES-GCM is required
for both versions before sending audio. The feature uses the existing encrypted ENet control
socket and adds no listening port.

Control type `0x5505`, channel `0x06`, carries unreliable, unsequenced messages.
The encrypted payload is a 16-byte header followed by one raw Opus packet
(maximum 1024 bytes). All integers are little endian:

| Offset | Size | Value |
| --- | --- | --- |
| 0 | 1 | Version, 1 or 2 |
| 1 | 1 | Bit 0: 1 = audio, 0 = stop/mute. Bit 1 reserved (0). Bits 2–7: codec epoch on audio, 0 on stop |
| 2 | 2 | Samples per frame: v1 = 960; v2 = 240 |
| 4 | 4 | Packet sequence, modulo 2^32 |
| 8 | 8 | Capture timestamp, 48 kHz sample clock |
| 16 | 0–1024 | Mono 48 kHz Opus, v1 = 20 ms, v2 = 5 ms; empty only for stop |

The sender increments the sequence for both audio and stop. The host rejects
old/duplicate frames and reordered stops, and compares capture timestamp deltas
without requiring synchronized clocks. Counters continue across capture restarts
within a streaming session; STOP consumes a sequence number. A duration change
requires STOP first. A receiver reset marker survives an immediate STOP/restart
pair so the worker clears old PCM even when both arrive before its next wake. A 500 ms input timeout covers lost STOP and client crashes.

v1 retains a 40–80 ms adaptive target. v2 starts at 10 ms, grows by 5 ms once per missing
packet up to 80 ms, then conceals real loss instead of waiting repeatedly, and removes one frame of delay after five seconds
of stable delivery. Duplicates and stale replays do not inflate the target.
Playout deadlines use the packet duration and retain cadence across ordinary
scheduler lateness; stalls re-anchor instead of producing catch-up bursts.
Missing frames use Opus PLC, and the queue trims excessive delay to handle sender
clock drift. The PCM ring normally holds at most 40 ms for v1 and 15 ms for v2. Three short frames
absorb a late/on-time decode pair across fractional graph quanta without clipping;
overrun still evicts complete frames. If hardware imposes larger graph quanta,
v2 allows the observed quantum plus two frames, capped at 40 ms, so a declined
latency request does not create permanent truncation. Stop clears queued speech.
Decoding and PipeWire/Pulse work run outside the ENet thread.

With negotiated capture demand (see [phone camera](phone_camera.md#capture-demand-v1)),
a client sends nothing while no application records from the source. Recording
applications see silence for about 10–25 ms plus one network round trip after they
start, until the resumed audio arrives; once flowing, latency is unchanged.

The virtual source requests per-stream `node.latency=240/48000` for v2 (5 ms),
or the existing `480/48000` for v1. This is a request; the driver and other streams
can impose a larger quantum. No global graph quantum or session settings change.

The native `PW_DIRECTION_OUTPUT` source has `media.class=Audio/Source`, stable
name `sunshine_microphone`, and description **Sunshine Microphone**. One session
at a time owns its audio. After its first use, the node remains silent across
mute, pause, and reconnect so recording applications keep their existing links.
It disappears when Sunshine exits. No previous speech remains queued on stop.

Porta builds display this same stable source as **Porta Microphone**. The guardian
continues to identify it by `sunshine_microphone`; branding does not change the
default-source switch or restore behavior. Ordinary Sunshine builds retain
**Sunshine Microphone**.

Porta creates only the negotiated stereo, 5.1 or 7.1 output, displayed as
**Porta (remote speaker)**, when that virtual output is selected. Device discovery
does not create the other layouts. The stable internal names remain
`sink-sunshine-stereo`, `sink-sunshine-surround51` and `sink-sunshine-surround71`.
After capture ends, a retained controller can replace its owned sink for the next
session's channel count; it never replaces a sink still used by an active capture.
The controller also adopts the designated `sink-sunshine-*` virtual modules left
by an older host, replacing them with the single branded output on selection.
Hardware devices and unrelated modules are not renamed or removed. Non-Porta
builds retain all three virtual outputs.

PulseAudio compatibility exposes a monitor for each sink, including virtual
ones. The single selected output therefore still has a **Monitor of Porta
(remote speaker)** source in Pulse tools and apps that explicitly list monitors.
This is the output capture endpoint, not another remote microphone. It remains
available because streaming records it with the existing low-latency buffer
settings. Hiding the entire PipeWire node would also hide the selectable speaker;
no global device rules or session policy are changed to suppress its monitor.
Native PipeWire has one remote `Audio/Source` node: **Porta Microphone**.

An independent, unprivileged guardian uses PulseAudio's default-source API,
mirroring the existing default-sink switch. It remembers the previous default
in memory, selects the phone source for that streaming session, and restores the
previous source when its parent lifetime pipe closes, including after a host
crash. Muting keeps the selected phone source silent until unmute or disconnect.
An explicit user selection while streaming is respected. No account details or
source names are written to a state file.

Both Sunshine and Porta default `microphone_switch_default` to `enabled`. The
Porta service honors `microphone_switch_default = disabled` in
`~/.config/porta/host/host.conf` to opt out; applications can still select
**Porta Microphone** (or **Sunshine Microphone** in upstream builds) explicitly.
Hosting and outgoing Porta connections are
mutually exclusive: the client's LocalRoleGuard blocks outgoing connections
while hosting, and the host rejects launch/resume while the outgoing lock is held.
The previous feedback-loop workaround is no longer needed. On the first launch
after upgrading, Porta removes only the exact old seeded
`microphone_switch_default = disabled` line and records the migration. Subsequent
explicit choices are retained.

The Android sender uses `VOICE_RECOGNITION`, requests platform AEC/NS where
available, and uses the bundled libopus encoder. Both clients use VOIP at 40 kbps
for v1 and RESTRICTED_LOWDELAY at 48 kbps for v2. Five-millisecond frames require
CELT/restricted-low-delay; VOIP would silently permit a longer coding mode. Recognition was selected
after device probes initialized both sources and effects successfully but
communication returned silence. For negotiated microphone sessions, the client
disables ENet's RTT-based
unreliable packet deceleration. At its minimum, that throttle can silently discard
31 of 32 frames locally even when `enet_peer_send()` succeeds, leaving 640 ms
between 20 ms voice packets. Audio stays unreliable and unsequenced; no queued
speech is retransmitted. AudioRecord starts before encoder initialization so hardware
warm-up overlaps encoder setup on unmute. Android retains its Android 10+
capture support gate; it no longer depends on a vendor MediaCodec Opus encoder.
Encoder creation or encoding failures leave desktop streaming running.

At 200 packets/s, v2's 16-byte microphone header adds 25.6 kbps, and control-v2
AES-GCM framing adds another 44.8 kbps before ENet/UDP/IP. The 48 kbps setting is
the codec budget, not total network bandwidth. The desktop test reports measured
codec/envelope rates and encode/decode CPU, and compares synthetic aligned SNR;
real speech, AEC/NS behavior, phone CPU and network loss still need a live check.

Focused tests:

```sh
heavy cmake --build cmake-build-kwin --target test_sunshine
cmake-build-kwin/tests/test_sunshine --gtest_filter='Microphone.*'
heavy python3 tests/integration/linux/porta_microphone_isolated.py ARTIFACT_DIR
```

The isolated harness first verifies one Porta output and microphone, stereo to
5.1 to 7.1 to stereo replacement with a retained controller, real monitor capture
on every channel, and default-sink restoration. It then runs the microphone
checks below. It starts private PipeWire/Pulse and D-Bus servers and enables
`SUNSHINE_TEST_MICROPHONE_INTEGRATION` only inside that environment. It
feeds synthetic Opus, records the native source with `pw-record`, checks a 733 Hz
tone (which exposes whole-frame skips), reports v1/v2 `latency_ms` in
`latency.json` (v2 must stay under 50 ms and improve on v1), snapshots private
PipeWire quantum and per-stream properties, and
checks recording continuity across a receiver reconnect. It also checks default
switching and restoration on disconnect and host SIGKILL, explicit user selection,
and disabled switching. It requires `pw-record`, `stdbuf`, `pw-top`, `pw-dump`, `pactl`, PipeWire, WirePlumber
and `dbus-run-session` in PATH and never records a physical microphone or changes
the real desktop's defaults. Running the C++ integration tests directly with the
opt-in variable would change the selected session's default input.

The recorder uses `stdbuf -o0` in both versions. Otherwise pw-record's stdout
batches 4096 bytes (42.7 ms) before the test can observe the captured samples.
Reported latency excludes that unrelated file-output batching; compare v1 and v2
from the same harness run. Historical buffered results are not directly comparable.
