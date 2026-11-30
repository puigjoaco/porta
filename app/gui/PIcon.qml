import QtQuick
import QtQuick.Controls.impl

import PortaTheme 1.0

// A single-color icon from res/porta (white SVGs tinted to `color`).
IconImage {
    property string glyph
    property int size: 24

    readonly property var designIcons: ({"settings":"gear","add":"plus","close":"x","back":"back","search":"search","power":"power","link":"link","refresh":"refresh","mic":"mic","camera":"cam","chevron_down":"chev"})
    source: glyph ? designIcons[glyph] ? "qrc:/res/porta/v3/icons/"+designIcons[glyph]+".svg" : "qrc:/res/porta/"+glyph+".svg" : ""
    sourceSize.width: size
    sourceSize.height: size
    width: size
    height: size
    color: Porta.surfaceTextVariant
}
