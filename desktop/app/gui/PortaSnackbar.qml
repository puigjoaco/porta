import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import PortaTheme 1.0

// Snackbar: inverse surface, radius 12, bottom-center 24 px above the edge, 4 s.
Popup {
    id: snackbar

    property string text
    property string actionText
    property var actionFn: null

    function show(message, action, fn) {
        text = message
        actionText = action || ""
        actionFn = fn || null
        hideTimer.restart()
        open()
    }

    parent: Overlay.overlay
    x: Math.round((parent.width - width) / 2)
    y: parent.height - height - 28
    width: Math.min(parent.width - 32, Math.max(288, implicitContentWidth + leftPadding + rightPadding))
    padding: 0
    modal: false
    focus: false
    closePolicy: Popup.NoAutoClose

    enter: Transition {
        NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Porta.fadeDuration }
    }
    exit: Transition {
        NumberAnimation { property: "opacity"; from: 1; to: 0; duration: Porta.fadeDuration }
    }

    Timer {
        id: hideTimer
        interval: 2600
        onTriggered: snackbar.close()
    }

    background: Rectangle {
        radius: Porta.radiusTile
        color: Porta.inverseSurface
    }

    leftPadding: 16
    rightPadding: actionText !== "" ? 8 : 16

    contentItem: RowLayout {
        spacing: 8
        implicitHeight: 48

        PText {
            Layout.fillWidth: true
            text: snackbar.text
            color: Porta.inverseSurfaceText
            elide: Text.ElideRight
        }

        AbstractButton {
            id: actionButton
            visible: snackbar.actionText !== ""
            implicitWidth: actionLabel.implicitWidth + 24
            implicitHeight: 36
            hoverEnabled: true
            onClicked: {
                var fn = snackbar.actionFn
                snackbar.close()
                if (fn) fn()
            }
            background: Rectangle {
                radius: height / 2
                color: Porta.inversePrimary
                opacity: actionButton.hovered ? 0.12 : 0
            }
            contentItem: PText {
                id: actionLabel
                text: snackbar.actionText
                weight: 500
                color: Porta.inversePrimary
                horizontalAlignment: Text.AlignHCenter
            }
        }
    }
}
