import QtQuick
import QtQuick.Controls.impl

import PortaTheme 1.0

// A single-color icon from res/porta (white SVGs tinted to `color`).
IconImage {
    property string glyph
    property int size: 24

    source: glyph ? "qrc:/res/porta/" + glyph + ".svg" : ""
    sourceSize.width: size
    sourceSize.height: size
    width: size
    height: size
    color: Porta.surfaceTextVariant
}
