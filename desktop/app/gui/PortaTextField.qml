import QtQuick
import QtQuick.Controls

import PortaTheme 1.0

// Outlined text field (56 px, radius 4) with a floating label, an error state
// (2 px error border and trailing icon) and supporting text below.
Item {
    id: field

    property alias text: input.text
    property alias input: input
    property string label
    property string errorText
    property bool readOnly: false
    property color labelBackground: Porta.surfaceContainerHigh
    // Keep room for supporting/error text so the dialog doesn't jump.
    property bool reserveSupportSpace: false

    signal accepted()

    readonly property bool hasError: errorText !== ""

    implicitWidth: 320
    implicitHeight: 56 + (hasError || reserveSupportSpace ? 20 : 0)

    function selectAll() { input.selectAll() }
    function forceInputFocus() { input.forceActiveFocus() }

    Rectangle {
        id: frame
        width: parent.width
        height: 56
        radius: Porta.radiusSmall
        color: "transparent"
        border.width: field.hasError || input.activeFocus ? 2 : 1
        border.color: field.hasError ? Porta.error
                                     : (input.activeFocus && !field.readOnly ? Porta.primary : Porta.outline)

        TextInput {
            id: input
            anchors.left: parent.left
            anchors.leftMargin: 16
            anchors.right: errorIcon.visible ? errorIcon.left : parent.right
            anchors.rightMargin: errorIcon.visible ? 8 : 16
            anchors.verticalCenter: parent.verticalCenter
            readOnly: field.readOnly
            color: field.readOnly ? Porta.surfaceTextVariant : Porta.surfaceText
            selectionColor: Porta.alpha(Porta.primary, 0.35)
            selectedTextColor: Porta.surfaceText
            font.family: Porta.fontFamily
            font.pixelSize: 16
            clip: true
            selectByMouse: true
            cursorDelegate: Rectangle {
                width: 1.5
                color: Porta.primary
                visible: input.cursorVisible
            }

            Keys.onReturnPressed: field.accepted()
            Keys.onEnterPressed: field.accepted()
        }

        PIcon {
            id: errorIcon
            anchors.right: parent.right
            anchors.rightMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            visible: field.hasError
            glyph: "error"
            size: 22
            color: Porta.error
        }

        // Floating label sitting on the border.
        Rectangle {
            x: 12
            y: -8
            width: floatingLabel.implicitWidth + 8
            height: 16
            color: field.labelBackground
            visible: field.label !== ""

            PText {
                id: floatingLabel
                anchors.centerIn: parent
                text: field.label
                size: 12
                lineHeightPx: 16
                color: field.hasError ? Porta.error
                                      : (input.activeFocus && !field.readOnly ? Porta.primary : Porta.surfaceTextVariant)
            }
        }
    }

    PText {
        anchors.top: frame.bottom
        anchors.topMargin: 4
        x: 16
        width: parent.width - 32
        text: field.errorText
        size: 12
        lineHeightPx: 16
        color: Porta.error
        wrapMode: Text.Wrap
        visible: field.hasError
    }
}
