import QtQuick
import QtQuick.Controls

import PortaTheme 1.0

// 40 × 40 round icon button with a 24 px glyph.
AbstractButton {
    id: control

    property string iconName
    property color iconColor: Porta.surfaceTextVariant
    property string tip: ""
    property bool pressedLook: false

    implicitWidth: 40
    implicitHeight: 40
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus

    Accessible.name: tip
    Keys.onReturnPressed: clicked()
    Keys.onEnterPressed: clicked()

    ToolTip.visible: tip !== "" && hovered
    ToolTip.delay: 1000
    ToolTip.timeout: 5000
    ToolTip.text: tip

    contentItem: Item {
        PIcon {
            anchors.centerIn: parent
            glyph: control.iconName
            size: 24
            color: control.iconColor
        }
    }

    background: Item {
        Rectangle {
            anchors.fill: parent
            radius: 20
            color: Porta.surfaceText
            opacity: control.down || control.pressedLook ? 0.10 : (control.hovered ? 0.08 : 0)
        }

        Rectangle {
            anchors.fill: parent
            anchors.margins: -4
            radius: width / 2
            color: "transparent"
            border.width: 2
            border.color: Porta.primary
            visible: control.visualFocus
        }
    }
}
