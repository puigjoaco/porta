import QtQuick

import PortaTheme 1.0

// The portal illustration (Android SessionPortalView), 384 × 330 logical px.
// lit: halo, floor beam, horizon and the lit door. Unlit: outlined door with
// the link-off glyph, used on failure pages.
Item {
    id: portal

    property bool lit: true

    implicitWidth: 384
    implicitHeight: 330

    // Halo: pulses between 80 % and 100 % of the brand glow.
    Canvas {
        id: glow
        anchors.fill: parent
        visible: portal.lit
        renderStrategy: Canvas.Cooperative
        opacity: Porta.brandGlow

        onPaint: {
            var ctx = getContext("2d")
            ctx.reset()
            ctx.save()
            ctx.translate(192, 172)
            ctx.scale(1, 161.5 / 170)
            var g = ctx.createRadialGradient(0, 0, 0, 0, 0, 170)
            g.addColorStop(0, "rgba(255,158,102,0.42)")
            g.addColorStop(0.55, "rgba(255,158,102,0.12)")
            g.addColorStop(1, "rgba(255,158,102,0)")
            ctx.fillStyle = g
            ctx.beginPath()
            ctx.arc(0, 0, 170, 0, Math.PI * 2)
            ctx.fill()
            ctx.restore()
        }

        SequentialAnimation on opacity {
            running: portal.lit && portal.visible && !Porta.reducedMotion
            loops: Animation.Infinite
            NumberAnimation { from: Porta.brandGlow * 0.8; to: Porta.brandGlow; duration: 2400; easing.type: Easing.InOutSine }
            NumberAnimation { from: Porta.brandGlow; to: Porta.brandGlow * 0.8; duration: 2400; easing.type: Easing.InOutSine }
        }
    }

    Canvas {
        id: door
        anchors.fill: parent
        renderStrategy: Canvas.Cooperative

        property bool dark: Porta.dark
        property bool lit: portal.lit
        onDarkChanged: requestPaint()
        onLitChanged: requestPaint()

        function doorPath(ctx) {
            ctx.beginPath()
            ctx.moveTo(134, 230)
            ctx.lineTo(134, 96)
            ctx.arc(192, 96, 58, Math.PI, 0, false)
            ctx.lineTo(250, 230)
            ctx.closePath()
        }

        onPaint: {
            var ctx = getContext("2d")
            ctx.reset()

            if (!portal.lit) {
                doorPath(ctx)
                ctx.fillStyle = Porta.surfaceContainerHigh
                ctx.fill()
                ctx.lineWidth = 1.5
                ctx.strokeStyle = Porta.outlineVariant
                ctx.stroke()
                ctx.beginPath()
                ctx.moveTo(40, 230)
                ctx.lineTo(344, 230)
                ctx.stroke()
                return
            }

            // Floor beam
            ctx.save()
            ctx.globalAlpha = Porta.brandGlow * 0.7
            var floor = ctx.createLinearGradient(0, 230, 0, 330)
            floor.addColorStop(0, "rgba(255,183,116,0.6)")
            floor.addColorStop(1, "rgba(255,183,116,0)")
            ctx.fillStyle = floor
            ctx.beginPath()
            ctx.moveTo(134, 230)
            ctx.lineTo(250, 230)
            ctx.lineTo(290, 330)
            ctx.lineTo(94, 330)
            ctx.closePath()
            ctx.fill()
            ctx.restore()

            // Horizon
            var horizon = ctx.createLinearGradient(20, 0, 364, 0)
            horizon.addColorStop(0, "rgba(255,183,116,0)")
            horizon.addColorStop(0.5, "rgba(255,241,218,0.6)")
            horizon.addColorStop(1, "rgba(255,183,116,0)")
            ctx.fillStyle = horizon
            ctx.fillRect(20, 229.4, 344, 1.2)

            // Door light
            var light = ctx.createLinearGradient(0, 38, 0, 230)
            light.addColorStop(0, "#D8467C")
            light.addColorStop(0.38, "#FF7A57")
            light.addColorStop(0.72, "#FFB774")
            light.addColorStop(1, "#FFF1DA")
            doorPath(ctx)
            ctx.fillStyle = light
            ctx.fill()

            // Core glow, clipped to the door
            ctx.save()
            doorPath(ctx)
            ctx.clip()
            ctx.translate(192, 232)
            ctx.scale(1, 70 / 84)
            var core = ctx.createRadialGradient(0, 0, 0, 0, 0, 84)
            core.addColorStop(0, "rgba(255,251,242,0.95)")
            core.addColorStop(0.45, "rgba(255,231,194,0.55)")
            core.addColorStop(1, "rgba(255,217,166,0)")
            ctx.fillStyle = core
            ctx.beginPath()
            ctx.arc(0, 0, 84, 0, Math.PI * 2)
            ctx.fill()
            ctx.restore()
        }
    }

    PIcon {
        visible: !portal.lit
        x: 180
        y: 146
        glyph: "link_off"
        size: 24
        color: Porta.surfaceTextVariant
    }
}
