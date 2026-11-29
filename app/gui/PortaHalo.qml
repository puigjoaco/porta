import QtQuick

import PortaTheme 1.0

// Brand halo: radial #FF9E66 at 42 % → 12 % → 0, pulsing 80–100 %.
Canvas {
    id: halo

    property real middleStop: 0.55

    renderStrategy: Canvas.Cooperative
    opacity: Porta.brandGlow

    onWidthChanged: requestPaint()
    onHeightChanged: requestPaint()

    onPaint: {
        var ctx = getContext("2d")
        ctx.reset()
        var r = Math.min(width, height) / 2
        var g = ctx.createRadialGradient(width / 2, height / 2, 0, width / 2, height / 2, r)
        g.addColorStop(0, "rgba(255,158,102,0.42)")
        g.addColorStop(middleStop, "rgba(255,158,102,0.12)")
        g.addColorStop(1, "rgba(255,158,102,0)")
        ctx.fillStyle = g
        ctx.beginPath()
        ctx.arc(width / 2, height / 2, r, 0, Math.PI * 2)
        ctx.fill()
    }

    SequentialAnimation on opacity {
        running: halo.visible && !Porta.reducedMotion
        loops: Animation.Infinite
        NumberAnimation { from: Porta.brandGlow * 0.8; to: Porta.brandGlow; duration: 2400; easing.type: Easing.InOutSine }
        NumberAnimation { from: Porta.brandGlow; to: Porta.brandGlow * 0.8; duration: 2400; easing.type: Easing.InOutSine }
    }
}
