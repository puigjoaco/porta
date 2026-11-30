# Desktop UI v3

The home, settings, pairing and connection surfaces use the Porta B · Volumen
reference. The reference drawing, geometry, colors, small SVG doors, light PNGs
and line icons were copied unchanged into `app/res/porta/v3`. Inter remains the
bundled variable font. This UI requires Qt 6.8 or newer.

Home keeps the selected host separate from its action. Arrow keys select even
when a device row or its action button has focus,
Enter runs the selected action, and the most recently used computer is selected
at launch. Reconnection at launch remains opt-in. The device context menu keeps
applications, hidden applications, rename, details, re-pair and removal reachable.
All previous settings remain available in Advanced. No preference migration is
needed.

`HostController` invokes `porta-hostctl` asynchronously with a fixed argument
list. It uses the same incoming-status interpretation as `LocalRoleGuard`.
The actual hosting action delegates authorization to that helper's polkit path.

## Local host controls

`porta-hostctl status --json` includes pending pairings, linked devices and
availability of local controls. Incoming PIN approval/rejection, client removal
and ending an incoming session use the owning host uid's private Unix socket.
The app launches the helper asynchronously, sends PINs on stdin and displays
completion or errors. These actions use no web page or web credentials. Only
service enable/disable uses the existing polkit path. The host repository's
`docs/porta-local-controls.md` documents the protocol and security boundary.

The incoming pairing dialog keeps the selected request stable while other
requests arrive and advances through the pending requests. While a host action is
pending, incoming Cancel/Close/Leave controls are disabled and the dialog explains
that submitted approval cannot be cancelled. Rejection is available again if
approval fails. Settings lists actual
paired incoming clients separately from the outgoing discovered-computer list.
The controlled-state strip ends the incoming stream without changing hosting.
Disconnect uses an independent helper process and remains available while another
host action waits for authorization or approval.

The capture chip has animated busy indicators, individual shortcut keycaps,
350 ms entry and 400 ms exit fades. SDL timer messages drive raster updates;
video frames do not redraw it. Stable chips sleep until their expiry. Muted
microphone warnings persist; reduced motion skips fades. The empty state has a
traveling shimmer, and phone guidance includes a prompt facsimile and numbered
permission steps.

## Current integration limits

The stream is a separate SDL window. The portal redraws the opening rectangle,
reverses from its current position on cancellation, and crosses before SDL takes
over the UI thread. Blending actual remote frames behind QML is not implemented.
Platform font rasterization and small lighting/spacing differences remain in
reference comparisons.

Original upstream attribution remains in the license notices. The product
surfaces use the Porta name.

## Headless verification

Build the application using its normal qmake build with `heavy make -j8`.
Build the fixture in a separate directory:

```
qmake6 /absolute/path/to/tests/qml_v3_test.pro
make -j4
PORTA_CAPTURE_DIR=/absolute/path/to/captures \
QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software \
QT_QUICK_CONTROLS_STYLE=Basic heavy ./qml_v3_test \
  -input /absolute/path/to/tests/qml-v3
```

All device, hosting and preference objects in this fixture are mocks. It tests
selection/search, blocked actions, resize, mid-opening cancellation, fast
connection handover, incoming PIN approval/rejection, linked-device removal,
stream disconnect, shimmer motion and reduced motion, and captures both themes at 1280×800
and 420×880. The native host-controller test also uses a temporary fake helper;
it never invokes polkit or systemctl.

`pair_cancellation_test.cpp` and `cli_pair_completion_test.cpp` cover real HTTP
request cancellation and the CLI completion handler. The former links against
application objects except `main.o`; the latter links against the UI resource
objects and Qt Quick. Their invocation and outputs are recorded in the task's
verification report.

## Advisory lifecycle corrections

Pairing pages cancel and disconnect when removed from StackView, even when the
existing page object survives. The code dialog uses a modal Popup to contain
keyboard focus and restore the prior control; outgoing Cancel remains available
during a request, and the card consumes clicks. Outgoing cancellation sends the
attempt's random salt to the host's pairing-cancel endpoint with a 1.5-second
cleanup limit. An immediate retry waits for the cancelled worker's HTTP cleanup;
cancelled results cannot overwrite the retry's waiting state.

Phone launch performs ADB and host-role preflight on a background task. The
`openFinished(serial, success)` signal reports completion within a seven-second
launch deadline. `close()` returns immediately, requests termination, and kills
an unresponsive scrcpy after two seconds; `closeFinished()` reports termination.
Cancelling preflight prevents its late result from launching a phone window.

