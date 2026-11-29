import QtQuick

import PortaTheme 1.0

// Text in the Porta type scale. Inter is a variable font, so weights are
// selected through the "wght" axis instead of synthesized bold.
Text {
    property int size: 14
    property int lineHeightPx: 20
    property int weight: 400

    color: Porta.surfaceText
    font.family: Porta.fontFamily
    font.pixelSize: size
    font.variableAxes: ({ "wght": weight })
    lineHeightMode: Text.FixedHeight
    lineHeight: lineHeightPx
    verticalAlignment: Text.AlignVCenter
    textFormat: Text.PlainText
}
