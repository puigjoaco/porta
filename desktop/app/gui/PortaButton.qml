import QtQuick
import QtQuick.Controls

import PortaTheme 1.0

// Pill button. kind: "filled", "tonal", "container", "destructive", "text", "textError".
// size: "small" (36), "normal" (40), "large" (48, min width 280).
Button {
    id: control

    property string kind: "filled"
    property string size: "normal"
    property string iconName: ""
    property bool busy: false
    property bool elevated: false

    readonly property bool isText: kind === "text" || kind === "textError"
    readonly property color fillColor: {
        if (!enabled && !isText) return Porta.alpha(Porta.surfaceText, 0.12)
        switch (kind) {
        case "tonal": return Porta.secondaryContainer
        case "container": return Porta.primaryContainer
        case "destructive": return Porta.error
        case "filled": return Porta.primary
        default: return "transparent"
        }
    }
    readonly property color labelColor: {
        if (!enabled) return Porta.alpha(Porta.surfaceText, 0.38)
        switch (kind) {
        case "tonal": return Porta.secondaryContainerContent
        case "container": return Porta.primaryContainerContent
        case "destructive": return Porta.errorContent
        case "filled": return Porta.primaryContent
        case "textError": return Porta.error
        default: return Porta.primary
        }
    }

    implicitHeight: size === "small" ? 36 : (size === "large" ? 48 : 40)
    implicitWidth: Math.max(size === "large" ? 280 : 0, contentItem.implicitWidth + leftPadding + rightPadding)
    leftPadding: isText ? 12 : (size === "small" ? 16 : 24)
    rightPadding: leftPadding
    topPadding: 0
    bottomPadding: 0
    topInset: 0
    bottomInset: 0
    leftInset: 0
    rightInset: 0
    focusPolicy: Qt.StrongFocus
    hoverEnabled: true

    font.family: Porta.fontFamily
    font.pixelSize: 14

    Keys.onReturnPressed: clicked()
    Keys.onEnterPressed: clicked()

    contentItem: Item {
        implicitWidth: row.implicitWidth
        implicitHeight: row.implicitHeight

        Row {
            id: row
            anchors.centerIn: parent
            spacing: 8

            PortaSpinner {
                visible: control.busy
                size: 18
                strokeWidth: 2
                color: control.labelColor
                anchors.verticalCenter: parent.verticalCenter
            }
            PIcon {
                visible: !control.busy && control.iconName !== ""
                glyph: control.iconName
                size: 18
                color: control.labelColor
                anchors.verticalCenter: parent.verticalCenter
            }
            PText {
                text: control.text
                weight: 500
                color: control.labelColor
                anchors.verticalCenter: parent.verticalCenter
                elide: Text.ElideRight
            }
        }
    }

    background: Rectangle {
        implicitHeight: control.implicitHeight
        radius: height / 2
        color: control.fillColor

        // Light theme: the container button floats with a soft shadow.
        layer.enabled: false

        Rectangle {
            anchors.fill: parent
            radius: parent.radius
            color: control.labelColor
            opacity: control.down ? 0.10 : (control.hovered || control.visualFocus ? 0.08 : 0)
        }

        // Keyboard / gamepad focus ring: 2 px primary with a 2 px offset.
        Rectangle {
            anchors.fill: parent
            anchors.margins: -4
            radius: height / 2
            color: "transparent"
            border.width: 2
            border.color: Porta.primary
            visible: control.visualFocus
        }

        Rectangle {
            visible: control.elevated && !Porta.dark && control.enabled
            z: -1
            anchors.fill: parent
            anchors.topMargin: 2
            anchors.bottomMargin: -3
            radius: height / 2
            color: Porta.shadow
            opacity: 0.6
        }
    }
}
