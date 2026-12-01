import QtQuick
import QtQuick.Controls
import PortaTheme 1.0
import SystemProperties 1.0

PortaDialog {
    id: dialog
    titleText: qsTr("Licenses")
    dialogWidth: 760
    height: Math.min(600, (Overlay.overlay ? Overlay.overlay.height : 648) - 48)

    onOpened: notices.forceActiveFocus()

    ScrollView {
        anchors.fill: parent
        clip: true
        TextArea {
            id: notices
            text: SystemProperties.licenseNotices
            readOnly: true
            selectByMouse: true
            wrapMode: TextEdit.Wrap
            textFormat: TextEdit.PlainText
            background: Rectangle {color:Porta.tile2;radius:12}
            padding:16
            color: Porta.surfaceText
            font.family: Porta.fontFamily
            Accessible.name: dialog.titleText
        }
    }

    actions: PortaButton {
        kind:"solid"
        text: qsTr("Close")
        onClicked: dialog.close()
    }
}
