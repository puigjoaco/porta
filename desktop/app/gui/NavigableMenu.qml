import QtQuick
import QtQuick.Controls

import PortaTheme 1.0

Menu {
    property var initiator

    topPadding: 6
    bottomPadding: 6
    leftPadding: 0
    rightPadding: 0
    implicitWidth: Math.max(224, contentItem.implicitWidth)
    modal: false
    dim: false

    enter: Transition {
        NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Porta.fadeDuration / 2 }
    }
    exit: Transition {
        NumberAnimation { property: "opacity"; from: 1; to: 0; duration: Porta.fadeDuration / 2 }
    }

    background: Rectangle {
        implicitWidth: 224
        radius: Porta.radiusTile
        color: Porta.surfaceContainerHigh
        border.width: Porta.dark ? 1 : 0
        border.color: Porta.outlineVariant

        Rectangle {
            z: -1
            anchors.fill: parent
            anchors.margins: -1
            anchors.topMargin: 1
            anchors.bottomMargin: -4
            radius: parent.radius + 1
            color: Porta.shadow
            opacity: Porta.dark ? 0.8 : 0.5
        }
    }

    onOpened: {
        // If the initiating object currently has keyboard focus,
        // give focus to the first visible and enabled menu item
        if (initiator && initiator.activeFocus) {
            for (var i = 0; i < count; i++) {
                var item = itemAt(i)
                if (item.visible && item.enabled && item.focusPolicy !== Qt.NoFocus) {
                    item.forceActiveFocus(Qt.TabFocusReason)
                    break
                }
            }
        }
    }
}
