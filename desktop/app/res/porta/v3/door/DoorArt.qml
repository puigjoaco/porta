import QtQuick
import QtQuick.Shapes
import "DoorGeometry.js" as Geo
import "DoorColors.js" as Col

// Porta · the B · Volumen door drawing — REFERENCE (verified offscreen on Qt 6.10.2, see SPEC.md § Puerta).
// It draws only; DeviceDoor (the panel), the settings card and the Conectar portal set its numbers.
// Default opening: the 460×318 scene (opening 192×254 at 134,26, floor 280) fitted into the item.
// The portal overrides ox/ot/ow/ofl with an animated rectangle in its own pixels.
// Needs Qt ≥ 6.8 (ShapePath.fillTransform, CurveRenderer).
Item {
    id: door

    // ── inputs ──
    property bool dark: true
    property string ramp: "warm"        // warm | live | attn | ash
    property real leafAngle: 70         // 0 shut … 90 edge-on
    property real light: 1              // the room beyond, reveal, sill and the lit side of the leaf
    property real leak: 0               // light round a shut leaf (this computer, closed)
    property real glow: 1               // halo + floor spill (PNG)
    property real ring: 0               // live ring (0/1)
    property bool dashed: false         // not linked: a dashed outline only
    property bool floorLine: true
    property bool showKnob: true
    property string breathe: "none"     // none | halo (open, 7 s) | light (wait, 2.4 s) | leak (pending/search, 2.4 s)
    property bool animated: true

    // ── opening rectangle (item px) ──
    readonly property real k: Math.min(width / 460, height / 318)
    readonly property real offX: (width - 460 * k) / 2
    readonly property real offY: (height - 318 * k) / 2
    property real ox: offX + 134 * k
    property real ot: offY + 26 * k
    property real ow: 192 * k
    property real ofl: offY + 280 * k

    readonly property var g: Geo.frame(ox, ot, ow, ofl, leafAngle, "scene")
    readonly property var c: Col.door(ramp, dark)
    readonly property real u: g.u

    // ramp colours as properties so a ramp change can ColorAnimation (600 ms) and everything derived follows
    property color s0: Col.ramp(ramp, dark)[0]
    property color s1: Col.ramp(ramp, dark)[1]
    property color s2: Col.ramp(ramp, dark)[2]
    property color s3: Col.ramp(ramp, dark)[3]
    property color s4: Col.ramp(ramp, dark)[4]
    Behavior on s0 { enabled: door.animated; ColorAnimation { duration: 600; easing.type: Easing.BezierSpline; easing.bezierCurve: [0.2, 0.8, 0.2, 1, 1, 1] } }
    Behavior on s1 { enabled: door.animated; ColorAnimation { duration: 600; easing.type: Easing.BezierSpline; easing.bezierCurve: [0.2, 0.8, 0.2, 1, 1, 1] } }
    Behavior on s2 { enabled: door.animated; ColorAnimation { duration: 600; easing.type: Easing.BezierSpline; easing.bezierCurve: [0.2, 0.8, 0.2, 1, 1, 1] } }
    Behavior on s3 { enabled: door.animated; ColorAnimation { duration: 600; easing.type: Easing.BezierSpline; easing.bezierCurve: [0.2, 0.8, 0.2, 1, 1, 1] } }
    Behavior on s4 { enabled: door.animated; ColorAnimation { duration: 600; easing.type: Easing.BezierSpline; easing.bezierCurve: [0.2, 0.8, 0.2, 1, 1, 1] } }

    // colour helpers: color-mix(in srgb, a t, b) and alpha. Both arguments must be `color` values, not strings.
    function mix(a, b, t) { return Qt.rgba(a.r * t + b.r * (1 - t), a.g * t + b.g * (1 - t), a.b * t + b.b * (1 - t), 1) }
    function al(col, x) { return Qt.rgba(col.r, col.g, col.b, col.a * x) }
    // reveal and leaf: the ramp mixed into the wall colour (dark) or into near-white (light)
    readonly property color w0: dark ? "#161617" : "#F4F2F1"
    readonly property color w1: dark ? "#141415" : "#F6F1EE"
    readonly property color w2: dark ? "#141415" : "#FFF4EC"
    readonly property color w3: dark ? "#0D0D0E" : "#ECE8E7"
    readonly property color w4: dark ? "#0D0D0E" : "#FFFFFF"
    readonly property color rv0: dark ? mix(s1, w0, 0.16) : mix(s3, w0, 0.12)
    readonly property color rv1: dark ? mix(s1, w1, 0.42) : mix(s3, w1, 0.30)
    readonly property color rv2: dark ? mix(s2, w2, 0.85) : mix(s3, w2, 0.62)
    readonly property color lf0: dark ? mix(s1, w3, 0.26) : mix(s1, w3, 0.14)
    readonly property color lf1: dark ? mix(s2, w4, 0.72) : mix(s3, w4, 0.30)
    readonly property color sun: Col.SUN
    readonly property color ink: c.floorInk

    // breathing multipliers
    property real haloBreath: 1
    property real haloScale: 1
    property real lightBreath: 1
    property real leakBreath: 1
    SequentialAnimation on haloBreath {
        running: door.animated && door.breathe === "halo"; loops: Animation.Infinite
        NumberAnimation { from: 0.85; to: 1; duration: 3500; easing.type: Easing.InOutSine }
        NumberAnimation { from: 1; to: 0.85; duration: 3500; easing.type: Easing.InOutSine }
    }
    SequentialAnimation on haloScale {
        running: door.animated && door.breathe === "halo"; loops: Animation.Infinite
        NumberAnimation { from: 0.98; to: 1.03; duration: 3500; easing.type: Easing.InOutSine }
        NumberAnimation { from: 1.03; to: 0.98; duration: 3500; easing.type: Easing.InOutSine }
    }
    SequentialAnimation on lightBreath {
        running: door.animated && door.breathe === "light"; loops: Animation.Infinite
        NumberAnimation { from: 0.5; to: 1; duration: 1200; easing.type: Easing.InOutSine }
        NumberAnimation { from: 1; to: 0.5; duration: 1200; easing.type: Easing.InOutSine }
    }
    SequentialAnimation on leakBreath {
        running: door.animated && door.breathe === "leak"; loops: Animation.Infinite
        NumberAnimation { from: 0.5; to: 1; duration: 1200; easing.type: Easing.InOutSine }
        NumberAnimation { from: 1; to: 0.5; duration: 1200; easing.type: Easing.InOutSine }
    }
    readonly property string glowRamp: ramp === "ash" ? "" : ramp

    // ── 1. floor line ──
    Rectangle {
        visible: door.floorLine
        x: door.g.floor.x1; y: door.g.floor.y; width: door.g.floor.x2 - door.g.floor.x1; height: 1
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0; color: door.al(door.ink, 0) }
            GradientStop { position: 0.3; color: door.al(door.ink, 0.09) }
            GradientStop { position: 0.7; color: door.al(door.ink, 0.09) }
            GradientStop { position: 1; color: door.al(door.ink, 0) }
        }
    }
    // ── 2. soft light on our side (pre-rendered; Qt picks the @2x file on HiDPI) ──
    Image {
        visible: !door.dashed && door.glowRamp !== "" && door.glow > 0.002
        source: door.glowRamp ? "../light/halo-" + door.glowRamp + ".png" : ""
        x: door.g.halo.x; y: door.g.halo.y; width: door.g.halo.w; height: door.g.halo.h
        transformOrigin: Item.Center; scale: door.haloScale
        opacity: door.glow * door.c.haloOpacity * door.haloBreath * (door.breathe === "light" ? door.lightBreath : 1)
        smooth: true
    }
    Image {
        visible: !door.dashed && door.glowRamp !== "" && door.glow > 0.002
        source: door.glowRamp ? "../light/spill-" + door.glowRamp + ".png" : ""
        x: door.g.spill.x; y: door.g.spill.y; width: door.g.spill.w; height: door.g.spill.h
        opacity: door.glow * door.c.spillOpacity * (door.breathe === "light" ? door.lightBreath : 1)
        smooth: true
    }
    Image {
        visible: !door.dashed && door.leak > 0.002
        source: "../light/leak-warm.png"
        x: door.g.leakGlow.x; y: door.g.leakGlow.y; width: door.g.leakGlow.w; height: door.g.leakGlow.h
        opacity: door.leak * door.leakBreath
        smooth: true
    }

    // ── 3. the doorway ──
    Shape {
        id: art
        anchors.fill: parent
        visible: !door.dashed
        preferredRendererType: Shape.CurveRenderer
        readonly property real lt: door.light
        readonly property real lb: door.light * door.lightBreath     // the room beyond breathes in "wait"
        readonly property real lk: door.leak * door.leakBreath

        // reveal (the wall's thickness): neutral, then lit by the opening
        ShapePath {
            strokeColor: "transparent"
            fillGradient: LinearGradient { x1: 0; y1: door.g.reveal.y1; x2: 0; y2: door.g.reveal.y2
                GradientStop { position: 0; color: door.c.rvOff[0] }
                GradientStop { position: 1; color: door.c.rvOff[1] } }
            PathSvg { path: door.g.front }
        }
        ShapePath {
            strokeColor: "transparent"
            fillGradient: LinearGradient { x1: 0; y1: door.g.reveal.y1; x2: 0; y2: door.g.reveal.y2
                GradientStop { position: 0; color: door.al(door.rv0, art.lt) }
                GradientStop { position: 0.55; color: door.al(door.rv1, art.lt) }
                GradientStop { position: 1; color: door.al(door.rv2, art.lt) } }
            PathSvg { path: door.g.front }
        }
        // sill: where the light touches the floor
        ShapePath {
            strokeColor: "transparent"
            fillGradient: LinearGradient { x1: 0; y1: door.g.sillGrad.y1; x2: 0; y2: door.g.sillGrad.y2
                GradientStop { position: 0; color: door.al(door.s4, art.lt) }
                GradientStop { position: 1; color: door.al(door.s3, 0.7 * art.lt) } }
            PathSvg { path: door.g.sill }
        }
        // beyond the wall: dark when unlit, the sky ramp and the sun core when lit
        ShapePath {
            strokeColor: "transparent"; fillColor: door.c.beyondOff
            PathSvg { path: door.g.back }
        }
        ShapePath {
            strokeColor: "transparent"
            fillGradient: LinearGradient { x1: 0; y1: door.g.sky.y1; x2: 0; y2: door.g.sky.y2
                GradientStop { position: 0; color: door.al(door.s1, art.lb) }
                GradientStop { position: 0.34; color: door.al(door.s2, art.lb) }
                GradientStop { position: 0.7; color: door.al(door.s3, art.lb) }
                GradientStop { position: 1; color: door.al(door.s4, art.lb) } }
            PathSvg { path: door.g.back }
        }
        ShapePath {
            strokeColor: "transparent"
            fillGradient: RadialGradient {
                centerX: door.g.sun.x; centerY: door.g.sun.y; centerRadius: door.g.sun.r
                focalX: door.g.sun.x; focalY: door.g.sun.y; focalRadius: 0
                GradientStop { position: 0; color: door.al(door.sun, art.lb) }
                GradientStop { position: 0.3; color: door.al(door.s4, 0.9 * art.lb) }
                GradientStop { position: 0.62; color: door.al(door.s3, 0.35 * art.lb) }
                GradientStop { position: 1; color: door.al(door.s3, 0) } }
            fillTransform: PlanarTransform.fromScale(1, door.g.sun.sy, door.g.sun.x, door.g.sun.y)
            PathSvg { path: door.g.back }
        }
        // light round a shut leaf
        ShapePath {
            strokeColor: door.al(door.s3, 0.9 * art.lk); strokeWidth: 3 * door.u
            fillColor: door.al(door.s3, 0.9 * art.lk)
            PathSvg { path: door.g.back }
        }
        // the leaf (already clipped to the back opening): neutral panel, then lit from beyond
        ShapePath {
            strokeColor: "transparent"
            fillGradient: LinearGradient { x1: door.g.leafX0; y1: 0; x2: door.g.leafX1; y2: 0
                GradientStop { position: 0; color: door.c.pn[0] }
                GradientStop { position: 1; color: door.c.pn[1] } }
            PathSvg { path: door.g.leaf }
        }
        ShapePath {
            strokeColor: "transparent"
            fillGradient: LinearGradient { x1: door.g.leafX0; y1: 0; x2: door.g.leafX1; y2: 0
                GradientStop { position: 0; color: door.al(door.lf0, art.lt) }
                GradientStop { position: 1; color: door.al(door.lf1, art.lt) } }
            PathSvg { path: door.g.leaf }
        }
        ShapePath {
            strokeColor: "transparent"
            fillGradient: LinearGradient { x1: 0; y1: door.g.sky.y1; x2: 0; y2: door.g.sky.y2
                GradientStop { position: 0; color: door.al(door.s0, 0) }
                GradientStop { position: 0.6; color: door.al(door.s2, 0) }
                GradientStop { position: 1; color: door.al(door.s3, 0.34 * art.lt) } }
            PathSvg { path: door.g.leaf }
        }
        // the leaf's free edge, lit
        ShapePath {
            fillColor: "transparent"; capStyle: ShapePath.RoundCap
            strokeColor: door.al(door.s4, 0.9 * art.lt * door.g.edgeOpacity); strokeWidth: 1.6 * door.u
            PathSvg { path: door.g.edge }
        }
        // light under a shut leaf
        ShapePath {
            fillColor: "transparent"
            strokeColor: door.al(door.s4, art.lk); strokeWidth: 2 * door.u
            PathSvg { path: door.g.under }
        }
        // hairline where the wall face turns into the reveal (1 px at any size)
        ShapePath {
            fillColor: "transparent"; strokeColor: door.c.lip; strokeWidth: 1
            PathSvg { path: door.g.lip }
        }
    }
    // knob on a shut leaf
    Rectangle {
        visible: door.showKnob && !door.dashed && door.g.knob.opacity > 0
        x: door.g.knob.x - door.g.knob.r; y: door.g.knob.y - door.g.knob.r
        width: 2 * door.g.knob.r; height: width; radius: width / 2
        color: door.c.knob; opacity: door.g.knob.opacity
    }
    // live: a ring leaves the opening (scale 1→1.12 about the foot centre, .9→0, 2.2 s, ease-out)
    Shape {
        id: ringShape
        anchors.fill: parent
        visible: !door.dashed && door.ring > 0.002
        preferredRendererType: Shape.CurveRenderer
        property real p: 0
        opacity: door.ring * 0.9 * (1 - p)
        transform: Scale { origin.x: door.g.ringOrigin.x; origin.y: door.g.ringOrigin.y; xScale: 1 + 0.12 * ringShape.p; yScale: xScale }
        NumberAnimation on p { running: door.animated && ringShape.visible; from: 0; to: 1; duration: 2200; loops: Animation.Infinite; easing.type: Easing.OutCubic }
        ShapePath {
            fillColor: "transparent"; strokeColor: door.s3; strokeWidth: 2 * door.u
            PathSvg { path: door.g.lip }
        }
    }
    // not linked: dashed outline (dashPattern is in units of the stroke width: 6 px dash / 1.6 px = 3.75)
    Shape {
        anchors.fill: parent
        visible: door.dashed
        preferredRendererType: Shape.CurveRenderer
        ShapePath {
            fillColor: "transparent"; strokeColor: door.c.dash; strokeWidth: 1.6 * door.u
            strokeStyle: ShapePath.DashLine; dashPattern: [3.75, 3.75]
            PathSvg { path: door.g.lip }
        }
    }
}
