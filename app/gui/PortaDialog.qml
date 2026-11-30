import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import PortaTheme 1.0

// Porta dialog: surface_container_high, radius 28, padding 24, title 22/500,
// right-aligned actions 8 px apart. Esc or a click on the scrim cancels,
// except for destructive confirmations (closePolicy set by the caller).
NavigableDialog {
    id: dialog

    property string titleText
    property int dialogWidth: 460
    property alias actions: actionRow.data

    width: Math.min(dialogWidth, (parent ? parent.width : dialogWidth) - 32)
    padding: 28
    topPadding: titleText !== "" ? 0 : 24
    bottomPadding: 24
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    onOpened: focusAction(0)

    function focusAction(step) {
        var buttons = actionRow.children
        var current = -1
        for (var i = 0; i < buttons.length; i++) {
            if (buttons[i].activeFocus) current = i
        }
        for (var n = 0; n < buttons.length; n++) {
            var index = (current + (step || 1) * (n + 1) + buttons.length) % buttons.length
            if (buttons[index].visible && buttons[index].enabled) {
                buttons[index].forceActiveFocus(Qt.TabFocusReason)
                return
            }
        }
    }

    Overlay.modal: Rectangle {
        color: Porta.scrim
        Behavior on opacity { NumberAnimation { duration: Porta.fadeDuration } }
    }

    enter: Transition {
        NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Porta.fadeDuration }
        NumberAnimation { property: "scale"; from: 0.96; to: 1; duration: Porta.fadeDuration; easing.type: Easing.OutCubic }
    }
    exit: Transition {
        NumberAnimation { property: "opacity"; from: 1; to: 0; duration: Porta.fadeDuration / 2 }
    }

    background: Rectangle {
        radius: Porta.radiusDialog
        color: Porta.tile
        border.width: 1
        border.color: Porta.edge2

        Rectangle {
            visible: !Porta.dark
            z: -1
            anchors.fill: parent
            anchors.topMargin: 2
            anchors.bottomMargin: -6
            anchors.leftMargin: -2
            anchors.rightMargin: -2
            radius: parent.radius + 2
            color: Porta.shadow
            opacity: 0.55
        }
    }

    header: Item {
        implicitHeight: dialog.titleText !== "" ? titleLabel.implicitHeight + 24 + 16 : 0
        visible: dialog.titleText !== ""

        PortaIconButton {anchors.top:parent.top;anchors.right:parent.right;anchors.margins:14;iconName:"close";tip:qsTr("Close");onClicked:dialog.reject()}
        PText {
            id: titleLabel
            x: 24
            y: 24
            width: parent.width - 88
            text: dialog.titleText
            size: 25
            lineHeightPx: 28
            weight: 640
            wrapMode: Text.Wrap
        }
    }

    footer: Item {
        implicitHeight: actionRow.children.length > 0 ? actionRow.implicitHeight + 24 : 0
        visible: actionRow.children.length > 0

        RowLayout {
            id: actionRow
            anchors.right: parent.right
            anchors.rightMargin: 24
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 24
            spacing: 10
            Keys.onRightPressed: dialog.focusAction(1)
            Keys.onLeftPressed: dialog.focusAction(-1)
            Keys.onDownPressed: dialog.focusAction(1)
            Keys.onUpPressed: dialog.focusAction(-1)
        }
    }
}
