import QtQuick
import PortaTheme 1.0
import "qrc:/res/porta/v3/door"

// State changes animate only for the same device. Geometry remains the verified reference.
DoorArt {
    id: door
    Accessible.ignored: true
    property string mode: "open"
    property string deviceKey: ""
    property bool changingDevice: false
    readonly property bool instant: Porta.reducedMotion || changingDevice || mode === "dashed"
    readonly property real targetAngle: mode === "off" || mode === "closed" || mode === "search" ? 0 : mode === "wait" ? 54 : mode === "attn" ? 60 : 70
    dark: Porta.dark
    animated: !instant && visible
    ramp: mode === "live" ? "live" : mode === "attn" ? "attn" : mode === "dim" ? "ash" : "warm"
    leafAngle: targetAngle
    readonly property real targetLight: mode === "off" || mode === "closed" || mode === "search" || mode === "dashed" ? 0 : 1
    light: targetLight
    glow: mode === "off" || mode === "closed" || mode === "search" || mode === "dashed" || mode === "dim" ? 0 : 1
    leak: mode === "closed" || mode === "search" ? 1 : 0
    ring: mode === "live" ? 1 : 0
    dashed: mode === "dashed"
    breathe: mode === "wait" || mode === "attn" ? "light" : mode === "search" ? "leak" : mode === "open" ? "halo" : "none"
    onDeviceKeyChanged: { changingDevice = true; Qt.callLater(function() { changingDevice = false }) }
    Behavior on leafAngle {
        enabled: !door.instant
        NumberAnimation { duration: door.mode === "waking" ? 2200 : door.mode === "open" ? 1100 : door.mode === "closed" ? 700 : 600; easing.type: Easing.BezierSpline; easing.bezierCurve: [0.75,0,0.15,1,1,1] }
    }
    Behavior on light {
        enabled: !door.instant
        SequentialAnimation {
            PauseAnimation { duration: door.targetLight === 0 ? 350 : 0 }
            NumberAnimation { duration: door.mode === "waking" ? 900 : 450; easing.type: Easing.BezierSpline; easing.bezierCurve: [0.2,0.8,0.2,1,1,1] }
        }
    }
    Behavior on glow { enabled: !door.instant; NumberAnimation { duration: 450 } }
}
