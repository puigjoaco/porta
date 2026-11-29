import QtQuick
import QtQuick.Controls.impl

import PortaTheme 1.0

// The "porta" wordmark (259.34 × 93 viewBox), tinted on_surface.
Item {
    implicitWidth: 72
    implicitHeight: 26
    Accessible.role: Accessible.StaticText
    Accessible.name: "Porta"

    IconImage {
        anchors.fill: parent
        source: "qrc:/res/porta/wordmark.svg"
        // Fixed raster size: deriving it from the item size feeds back through layouts.
        sourceSize: Qt.size(520, 186)
        color: Porta.surfaceText
        fillMode: Image.PreserveAspectFit
        smooth: true
        mipmap: true
    }
}
