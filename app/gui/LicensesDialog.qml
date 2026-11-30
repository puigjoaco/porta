import QtQuick
import QtQuick.Controls
import PortaTheme 1.0
import SystemProperties 1.0

PortaDialog {
    id: dialog
    titleText: qsTr("Licenses")
    dialogWidth: 760
    height: Math.min(600, Overlay.overlay.height - 48)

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
            color: Porta.surfaceText
            font.family: Porta.fontFamily
            Accessible.name: dialog.titleText
        }
    }

    actions: PortaButton {
        text: qsTr("Close")
        onClicked: dialog.close()
    }
}
