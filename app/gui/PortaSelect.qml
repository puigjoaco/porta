import QtQuick
import QtQuick.Controls

import PortaTheme 1.0

// Settings select: value text plus chevron; opens a menu right-aligned below it.
// options: [{ text: "...", value: ... }, ...]
AbstractButton {
    id: control

    property var options: []
    property var currentValue
    property string displayText: {
        for (var i = 0; i < options.length; i++) {
            if (options[i].value === currentValue) {
                return options[i].text
            }
        }
        return ""
    }

    signal activated(var value)

    implicitHeight: 34
    implicitWidth: valueRow.implicitWidth + 12 + 6
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    Accessible.role: Accessible.ComboBox

    Keys.onReturnPressed: clicked()
    Keys.onEnterPressed: clicked()
    Keys.onSpacePressed: clicked()

    onClicked: {
        menu.popup(control, control.width - menu.width, control.height + 4)
    }

    contentItem: Item {
        Row {
            id: valueRow
            anchors.verticalCenter: parent.verticalCenter
            x: 12
            spacing: 2

            PText {
                anchors.verticalCenter: parent.verticalCenter
                text: control.displayText
                weight: 500
                color: control.hovered || menu.visible ? Porta.surfaceText : Porta.surfaceTextVariant
                elide: Text.ElideRight
            }
            PIcon {
                anchors.verticalCenter: parent.verticalCenter
                glyph: "chevron_down"
                size: 15
                rotation: 90
                color: control.hovered || menu.visible ? Porta.surfaceText : Porta.surfaceTextVariant
            }
        }
    }

    background: Item {
        Rectangle {
            anchors.fill: parent
            radius: 10
            color: Porta.tile3
            border.width: 1
            border.color: menu.visible ? Porta.focus : Porta.edge2
        }
        Rectangle {
            anchors.fill: parent
            anchors.margins: -4
            radius: 10
            color: "transparent"
            border.width: 2
            border.color: Porta.primary
            visible: control.visualFocus
        }
    }

    NavigableMenu {
        id: menu
        initiator: control

        Repeater {
            model: control.options
            delegate: NavigableMenuItem {
                required property var modelData
                text: modelData.text
                current: modelData.value === control.currentValue
                onTriggered: control.activated(modelData.value)
            }
        }
    }
}
