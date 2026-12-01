# Android and local roles

Porta starts scrcpy as a managed child process, without a shell. This keeps the
Apache-2.0 scrcpy implementation and server lifecycle upstream, avoids coupling
Porta to private scrcpy internals, and permits independent security updates.
The Qt device model and CLI share discovery and argument building. No phone UI
is implemented here.

## API for QML

Import `PhoneManager 1.0` and use the `PhoneManager` singleton as a ListView
model. Roles are `serial`, `name`, `state` (`device`, `unauthorized`, `offline`),
`transport` (`usb`, `wireless`, `emulator`) and `available`. Emulators are
reported but cannot be opened. The selected serial identifies an adb transport.
TLS service names and their advertised IP endpoints are deduplicated using the
Android serial embedded in the service instance; a USB transport with that serial
is also the same phone. Model names alone never merge phones. Remembered
endpoint identities also merge USB, TLS names and IP transports when multicast discovery is silent. Unmapped IP
transports remain separate.

Call `startDiscovery()` when the list is visible and `stopDiscovery()` when it
is hidden. Discovery runs asynchronously every three seconds, never overlaps,
and can be requested once with `refresh()`. While started, Porta independently
browses `_adb-tls-connect._tcp.local.` using its bundled QMdnsEngine, resolves
advertised addresses and calls the selected adb's `connect` for missing/offline
transports. It needs no mDNS support in adb. Each pass attempts at most two
connections (two seconds per command), at most one address per service; each
endpoint has a 30-second retry cooldown. IPv4 is preferred, with IPv6 alternatives
available on later passes. A changed port is eligible immediately. Authorized
wireless transports are remembered in the `phone/wirelessEndpoints` QSettings array, keyed by the physical
Android serial (from the TLS instance name, or a bounded `get-serialno` lookup;
when adb returns the IP transport itself, a read-only `shell getprop ro.serialno`
lookup supplies the stable serial). At most two authorized IP transports without
a current advertisement are probed per pass, with a 30-second probe cooldown; cached identities are rechecked to
handle DHCP address reuse. Failed reads retain the last known identity. USB-only,
unauthorized and unconfirmed advertisements never enroll a new phone.

Each discovery pass also retries remembered endpoints for absent/offline phones,
even after service removal or while Android suppresses multicast during sleep.
The two-attempt limit and 30-second endpoint cooldown cover both sources, and
persisted retry timestamps preserve the cooldown across restarts. An existing
authorized or unauthorized transport for that physical phone suppresses connects
through all its known aliases. A new advertisement for an enrolled phone adds its
new IP/port immediately; older endpoints remain until an authorized wireless
transport confirms the phone elsewhere. Confirmation retains the currently
listed and advertised endpoints and removes superseded addresses. A failed
endpoint is forgotten after 30 days since its first unsuccessful reconnect,
unless an authorized listing resets that failure period; mere absence or service
removal never expires it. No remembered endpoint creates a displayed device row.

`stopDiscovery()` removes the browser/resolvers,
cancels in-flight discovery/connection work and discards its result. A subsequent
manual `refresh()` can retry remembered endpoints without starting mDNS. The CLI
uses listing-only discovery and never reconnects. `discovering`, `lastError`,
`effectiveAdbPath`, `activeSerial`, and their notify signals expose state.
`open(serial)` validates availability, adb compatibility and the local role,
then starts scrcpy. It returns whether launch was submitted; process start or
runtime failures subsequently update `lastError`. `logMessage(text)` forwards
scrcpy output, including its FPS counter; `streamFinished(exitCode)` reports
termination. `close()` terminates only this manager's scrcpy child.
`previewCommand(serial)` returns a POSIX shell-quoted diagnostic command.

`adbPath` is an immediately persisted setting (`phone/adbPath` in Porta's
QSettings). Resolution order is `PORTA_ADB`, this setting, `ADB`, `adb` in PATH,
then `~/Android/Sdk/platform-tools/adb`. An invalid explicit selection fails
instead of silently selecting another binary. The selected absolute path is
always passed to scrcpy using its `ADB` environment variable. Porta never
requests `kill-server`, `tcpip`, pairing, phone settings changes, screen
power changes, or app installation.

Before server-touching commands, Porta runs the selected executable's local
`version` command and probes the existing local server's `host:version`
protocol over its socket. A protocol mismatch fails before invoking
`devices` or scrcpy. A refused connection permits the selected adb to start a
server. Uninspectable or nondefault endpoints fail closed. Custom
`ADB_SERVER_SOCKET`, `ANDROID_ADB_SERVER_ADDRESS` or server port values are
unsupported except explicit IPv4 localhost/5037. This guard prevents adb's
automatic restart on a protocol mismatch; it cannot coordinate an unrelated
program replacing the server between the probe and execution.

## CLI

```sh
porta phone list --json
porta phone open FAKE_SERIAL --dry-run
porta phone open FAKE_SERIAL
porta role status --json
```

`phone list --json` prints a JSON array with the same fields as the model.
Dry run performs discovery and prints the scrcpy command, without acquiring a
role or opening a window. For terminal-only machines, set
`QT_QPA_PLATFORM=offscreen` for list, dry run and role queries. Errors go to
stderr and return nonzero.

The initial streaming defaults are H.264, longest edge 1280, 8 Mbps, maximum
60 fps, zero video buffering, audio off, SDK keyboard and absolute SDK mouse,
no mipmaps, renderer chosen by SDL, and no automatic phone power or clipboard
changes. These are conservative low-overhead defaults, not a claim that
headless tests establish lowest input-to-display latency. UHID requires a
live device/layout and relative-pointer usability check; audio can use
`--audio-buffer=20` after an underrun test. Screen-off/stay-awake options must
be explicit UI choices later.

The title is `Porta — <phone model>`. Stock scrcpy 3.3 has no configurable quit
shortcut. The tested 3.3.4 build rejects `--shortcut-mod=lctrl+lalt` despite
its help text advertising combinations (upstream change #4741); Shift is not
an accepted modifier and Q is not a quit action. Porta preserves scrcpy's
`--shortcut-mod=lalt,lsuper` defaults.
Ctrl+Alt+Shift+Q therefore requires a scrcpy patch or a platform shortcut
integration. The window close button/WM close shortcut and `close()` work.

## Self filtering and roles

mDNS results and stored PC records are hidden when a concrete address is
loopback or matches a local interface (including IPv4-mapped IPv6). Link-local
IPv6 requires matching scope. Manual adds also resolve DNS in their worker
and reject local addresses. Names alone never identify this machine: duplicate
hostnames and mDNS collision renaming are common. Hidden records are preserved
on disk, and no pairing identity, host configuration or service is modified.

`LocalRoleGuard 1.0` exposes `LocalRoleGuard.query()`, also available as
`porta role status --json`. Fields are `outgoing_active`, `incoming_active`,
`host_status_known`, `can_start_outgoing`, `outgoing_lock`, and the raw `host`
object. The query inspects a per-user QLockFile at
`$XDG_RUNTIME_DIR/porta-outgoing.lock` (an app-data fallback is used where Qt
has no runtime directory). The lock survives for the entire phone process or
desktop connection, including desktop cleanup. Stale dead-process locks can
be recovered; age alone never expires a live stream's lock.

While acquiring an outgoing role, Porta queries `porta-hostctl status
--json` (bounded to 1.5 seconds). The JSON contract accepts an explicit
`busy` boolean, alternatively `streaming`, alternatively a nonempty
`current_client` string/object. `enabled` or `active` service state alone
never means streaming. A missing command, failed command, invalid JSON or
unrecognized busy state is unknown and does not block outgoing connections.
Busy hosts produce a clear incoming-stream error before a desktop or phone
connection starts.

The host task must refuse incoming streams while `outgoing_active` is true.
It must not recursively invoke this query while computing its own status.
The lock and status check provide client-side groundwork. A check on each
side alone cannot make simultaneous incoming/outgoing starts atomic; the
unified host must arbitrate both starts with a shared admission primitive.
This per-user contract also does not arbitrate streams across separate Unix
user sessions. The host integration must resolve these before promising a
machine-wide atomic lock.

## Packaging and wireless onboarding

Prefer Ubuntu's maintained `scrcpy (>= 3.3)` package for the first Ubuntu
release. Its Apache-2.0 license is compatible with Porta's GPLv3-or-later
distribution, and using a child process avoids importing implementation
internals. Preserve scrcpy copyright/license and any required notices when
bundling instead. Bundled releases also need FFmpeg/SDL and other dependency
license notices and a matching scrcpy server; never silently use a bundled adb.

Ubuntu scrcpy recommends adb. Installing with `--no-install-recommends`
preserves an existing SDK-only installation; an ordinary apt installation may
also install distribution adb. Select the existing SDK adb explicitly before
phone discovery when another tool owns the server. For users without adb,
offer distribution platform-tools or instructions to install official Android
SDK platform-tools, then save the selected path. Do not replace or restart a
running adb server to make a new installation work. The tested Ubuntu package
downloaded and verified its prebuilt matching server in its installation hook,
which packaging/offline-install validation must account for.

For Android 11+ wireless debugging, the UI must guide the user to Developer
options → Wireless debugging → Pair device with pairing code. With the same
selected adb executable, `adb pair <pairing-address>:<pairing-port>` prompts
for the displayed one-time code. The pairing port differs from the debugging
connection port. Porta discovers the TLS connection service itself and connects
using the selected adb while the Phones list is visible, including with adb
builds that lack working mDNS support. It never pairs automatically or prompts
for a code. Only `adb devices -l` determines the displayed rows and authorization
state after connection; a failed connect does not create a phone row. The CLI
continues to list existing transports without starting discovery or connecting.
Never fall back to unauthenticated port 5555 or enable legacy `adb tcpip`.
USB requires the user to enable USB debugging and approve the computer's RSA
prompt on the phone. Unauthorized/offline rows must offer that explanation
and refresh, rather than opening scrcpy.

## Unit tests

```sh
mkdir -p /tmp/porta-phone-test
cd /tmp/porta-phone-test
qmake6 /path/to/moonlight-qt/tests/phonebackend_test.pro QMDNS_LIBDIR=/path/to/build/qmdnsengine
make -j4
./phonebackend_test
```

Tests cover USB/TLS/IP parsing, Unicode/odd/missing models, unauthorized and
offline devices, path precedence and failure, protocol mismatch and malformed
replies, local IPv4/IPv6/scope filtering, quoted arguments, unavailable phones,
and role acquisition, busy rejection, release and unknown status handling.
Wireless tests inject mDNS messages and use a fake adb executable: service
resolution/removal/re-advertisement, port changes, pairing-service exclusion,
transport deduplication without collapsing same-model phones, connect decisions,
backoff (including across policy restarts), remembered-only reconnects, stable
identity probing, endpoint updates/expiry, command bounds, unauthorized results,
timeouts and stop/cancellation.
`./phonebackend_test --browse` runs an eight-second read-only LAN diagnostic
using the production mDNS browser and prints discovered connection endpoints;
it never resolves or invokes adb.
