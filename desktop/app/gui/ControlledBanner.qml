import QtQuick
import QtQuick.Layouts
import PortaTheme 1.0
Rectangle {
    id: banner
    property string controllerName: ""
    signal disconnectRequested()
    implicitHeight: Math.max(52,labels.implicitHeight+16)
    radius: 16; color: Porta.alpha(Porta.live,0.13); border.width: 1; border.color: Porta.alpha(Porta.live,0.38)
    RowLayout {
        anchors.fill: parent; anchors.leftMargin: 16; anchors.rightMargin: 8; anchors.topMargin: 7; anchors.bottomMargin: 7; spacing: 12
        SmallDoor { Layout.preferredWidth: 21; Layout.preferredHeight: 28; mode: "live" }
        PText { id: labels; Layout.fillWidth: true; text: qsTr("%1 is controlling this computer").arg(banner.controllerName); size: banner.width<=720?13.5:14.5; wrapMode: Text.Wrap }
        PortaButton { kind: "live"; size: "small"; implicitHeight: 38; text: qsTr("Disconnect"); onClicked: banner.disconnectRequested() }
    }
}
