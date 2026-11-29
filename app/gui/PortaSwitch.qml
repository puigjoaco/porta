import QtQuick
import QtQuick.Controls

import PortaTheme 1.0

// Material 3 switch, 52 × 32.
Switch {
    id: control

    padding: 0
    spacing: 0
    topInset: 0
    bottomInset: 0
    leftInset: 0
    rightInset: 0
    implicitWidth: 52
    implicitHeight: 32
    focusPolicy: Qt.StrongFocus
    hoverEnabled: true

    function activate() {
        toggle()
        toggled()
    }
    Keys.onReturnPressed: activate()
    Keys.onEnterPressed: activate()

    indicator: Rectangle {
        implicitWidth: 52
        implicitHeight: 32
        x: 0
        y: (control.height - height) / 2
        radius: 16
        color: control.checked ? Porta.primary : Porta.surfaceContainerHighest
        border.width: control.checked ? 0 : 2
        border.color: Porta.outline

        Rectangle {
            readonly property int thumb: control.checked || control.down ? 24 : 16
            width: thumb
            height: thumb
            radius: thumb / 2
            anchors.verticalCenter: parent.verticalCenter
            x: control.checked ? parent.width - width - 4 : (control.down ? 4 : 8)
            color: control.checked ? Porta.primaryContent : Porta.outline
            Behavior on x { NumberAnimation { duration: Porta.reducedMotion ? 0 : 120; easing.type: Easing.OutCubic } }
            Behavior on width { NumberAnimation { duration: Porta.reducedMotion ? 0 : 120 } }

            Rectangle {
                anchors.centerIn: parent
                width: 40
                height: 40
                radius: 20
                z: -1
                color: Porta.surfaceText
                opacity: control.hovered ? 0.08 : 0
            }
        }

        Rectangle {
            anchors.fill: parent
            anchors.margins: -4
            radius: height / 2
            color: "transparent"
            border.width: 2
            border.color: Porta.primary
            visible: control.visualFocus
        }
    }

    contentItem: Item {}
}
