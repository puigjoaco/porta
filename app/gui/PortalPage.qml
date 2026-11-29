import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import PortaTheme 1.0

// Shared layout for Conectando / Encendiendo / Cerrando and the in-place
// failure pages: portal illustration, title, status or detail, and the footer
// actions 32 px from the bottom. There is no header on these pages.
FocusScope {
    id: page

    property bool lit: true
    property string title
    property bool bigTitle: lit
    property string status
    property string detail
    property string primaryText
    property string secondaryText
    property bool secondaryDestructive: false

    signal primaryClicked()
    signal secondaryClicked()

    Keys.onEscapePressed: if (secondaryText !== "") secondaryClicked()
    Keys.onBackPressed: if (secondaryText !== "") secondaryClicked()

    Rectangle {
        anchors.fill: parent
        color: Porta.background
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Item { Layout.fillHeight: true }

        PortaPortal {
            Layout.alignment: Qt.AlignHCenter
            lit: page.lit
        }

        PText {
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: -60
            Layout.maximumWidth: Math.min(560, page.width - 48)
            text: page.title
            size: page.bigTitle ? 28 : 24
            lineHeightPx: page.bigTitle ? 36 : 32
            weight: 600
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            Accessible.role: Accessible.Heading
        }

        PText {
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: 4
            visible: page.status !== ""
            text: page.status
            color: Porta.surfaceTextVariant
            horizontalAlignment: Text.AlignHCenter
        }

        PText {
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: 8
            Layout.maximumWidth: Math.min(480, page.width - 48)
            visible: page.detail !== ""
            text: page.detail
            color: Porta.surfaceTextVariant
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
        }

        Item { Layout.fillHeight: true }

        ColumnLayout {
            Layout.alignment: Qt.AlignHCenter
            Layout.bottomMargin: 32
            Layout.topMargin: 16
            spacing: 8

            PortaButton {
                id: primaryButton
                Layout.alignment: Qt.AlignHCenter
                visible: page.primaryText !== ""
                kind: "filled"
                size: "large"
                text: page.primaryText
                onClicked: page.primaryClicked()
            }

            PortaButton {
                id: secondaryButton
                Layout.alignment: Qt.AlignHCenter
                visible: page.secondaryText !== ""
                kind: page.secondaryDestructive ? "textError" : "text"
                text: page.secondaryText
                onClicked: page.secondaryClicked()
            }
        }
    }

    function focusDefault() {
        if (primaryButton.visible) {
            primaryButton.forceActiveFocus()
        }
        else if (secondaryButton.visible) {
            secondaryButton.forceActiveFocus()
        }
        else {
            page.forceActiveFocus()
        }
    }
}
