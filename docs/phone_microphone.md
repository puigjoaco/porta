# Phone microphone extension

Linux builds with PipeWire capture support advertise `a=x-ss-microphone.version:1`
in RTSP DESCRIBE. Clients must negotiate that exact version and control-v2
AES-GCM before sending audio. Hosts and clients without this attribute continue
the existing protocol. The feature uses the existing encrypted ENet control
socket and adds no listening port.

Control type `0x5505`, channel `0x06`, carries unreliable, unsequenced messages.
The encrypted payload is a 16-byte header followed by one raw Opus packet
(maximum 1024 bytes). All integers are little endian:

| Offset | Size | Value |
| --- | --- | --- |
| 0 | 1 | Version, 1 |
| 1 | 1 | 1 = audio, 0 = stop/mute |
| 2 | 2 | Samples per frame, 960 |
| 4 | 4 | Packet sequence, modulo 2^32 |
| 8 | 8 | Capture timestamp, 48 kHz sample clock |
| 16 | 0–1024 | Mono 48 kHz Opus, exactly 20 ms; empty only for stop |

The sender increments the sequence for both audio and stop. The host rejects
old/duplicate frames and reordered stops, and compares capture timestamp deltas
without requiring synchronized clocks. A 40–80 ms adaptive reorder buffer uses
Opus PLC for missing frames and bounds pending audio to eight packets. The PCM
ring holds at most 40 ms and evicts a complete 20 ms frame on overrun to leave
headroom for graph quanta, rather than repeatedly clipping small sample ranges.
A 500 ms input timeout covers lost stop packets and client crashes. Decoding and PipeWire/Pulse work run outside the ENet thread.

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
available, and uses MediaCodec Opus at 40 kbps VBR. Recognition was selected
after device probes initialized both sources and effects successfully but
communication returned silence. For negotiated microphone sessions, the client
disables ENet's RTT-based
unreliable packet deceleration. At its minimum, that throttle can silently discard
31 of 32 frames locally even when `enet_peer_send()` succeeds, leaving 640 ms
between 20 ms voice packets. Audio stays unreliable and unsequenced; no queued
speech is retransmitted. AudioRecord starts before codec initialization so hardware
warm-up overlaps encoder setup on unmute.

Encoder availability is checked before capture;
an unavailable Android 10+ Opus encoder produces a clear message.

Focused tests:

```sh
cmake --build cmake-build-kwin --target test_sunshine
cmake-build-kwin/tests/test_sunshine --gtest_filter='Microphone.*'
heavy python3 tests/integration/linux/porta_microphone_isolated.py ARTIFACT_DIR
```

The isolated harness first verifies one Porta output and microphone, stereo to
5.1 to 7.1 to stereo replacement with a retained controller, real monitor capture
on every channel, and default-sink restoration. It then runs the microphone
checks below. It starts private PipeWire/Pulse and D-Bus servers and enables
`SUNSHINE_TEST_MICROPHONE_INTEGRATION` only inside that environment. It
feeds synthetic Opus, records the native source with `pw-record`, checks a 733 Hz
tone (which exposes whole-frame skips), measures packet-to-record latency, and
checks recording continuity across a receiver reconnect. It also checks default
switching and restoration on disconnect and host SIGKILL, explicit user selection,
and disabled switching. It requires `pw-record`, `pactl`, PipeWire, WirePlumber
and `dbus-run-session` in PATH and never records a physical microphone or changes
the real desktop's defaults. Running the C++ integration tests directly with the
opt-in variable would change the selected session's default input.
