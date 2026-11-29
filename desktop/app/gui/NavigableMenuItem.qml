import QtQuick
import QtQuick.Controls

import PortaTheme 1.0

MenuItem {
    id: control

    // Destructive items ("Quitar") use the error color.
    property bool destructive: false
    // Select menus mark the current option with a check.
    property bool current: false

    // Ensure focus can't be given to an invisible item
    enabled: visible
    height: visible ? implicitHeight : 0
    focusPolicy: visible ? Qt.TabFocus : Qt.NoFocus
    implicitHeight: 40
    leftPadding: 16
    rightPadding: 16
    hoverEnabled: true

    contentItem: Item {
        implicitWidth: label.implicitWidth + (control.current ? 30 : 0)
        implicitHeight: 40

        PText {
            id: label
            anchors.left: parent.left
            anchors.right: check.left
            anchors.verticalCenter: parent.verticalCenter
            text: control.text
            color: control.destructive ? Porta.error : Porta.surfaceText
            elide: Text.ElideRight
        }
        PIcon {
            id: check
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            visible: control.current
            glyph: "check"
            size: 18
            color: Porta.primary
        }
    }

    indicator: null
    arrow: null

    background: Rectangle {
        implicitWidth: 224
        color: control.highlighted || control.hovered || control.visualFocus
               ? Porta.hover(Porta.surfaceText) : "transparent"
    }

    onTriggered: {
        // We must close the context menu first or
        // it can steal focus from any dialogs that
        // onTriggered may spawn.
        menu.close()
    }

    Keys.onReturnPressed: {
        triggered()
    }

    Keys.onEnterPressed: {
        triggered()
    }

    Keys.onEscapePressed: {
        menu.close()
    }
}
