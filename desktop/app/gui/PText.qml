import QtQuick
import QtQuick.Layouts

import PortaTheme 1.0

// Text in the Porta type scale. Inter is a variable font, so weights are
// selected through the "wght" axis instead of synthesized bold.
Text {
    property real size: 14
    property real lineHeightPx: 20
    property int weight: 400

    color: Porta.surfaceText
    font.family: Porta.fontFamily
    // QFont.pixelSize is integer. Point sizes preserve the reference
    // half-pixel type sizes while keeping them in logical screen pixels.
    font.pointSize: size*0.75
    font.variableAxes: ({ "wght": weight, "opsz": size >= 25 ? 32 : 14 })
    font.features: ({ "cv11": 1, "ss03": 1 })
    lineHeightMode: Text.FixedHeight
    lineHeight: lineHeightPx
    Layout.preferredHeight: Math.ceil(Math.max(1,lineCount)*lineHeightPx+topPadding+bottomPadding)
    verticalAlignment: Text.AlignVCenter
    textFormat: Text.PlainText
}
