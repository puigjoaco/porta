import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PortaTheme 1.0
Item {
    id: bar
    property string computerName: ""
    property bool hosting: false
    property bool settings: false
    property bool subpage: false
    property string pageTitle: ""
    signal settingsRequested()
    signal addRequested()
    signal backRequested()
    implicitHeight: width<=720 ? 56 : 60
    RowLayout {
        anchors.fill: parent; anchors.leftMargin: bar.width<=720 ? 16 : 24; anchors.rightMargin: 18; spacing: 12
        Image { visible: !bar.subpage; source: "qrc:/res/porta/v3/icons/porta-mark.svg"; Layout.preferredWidth: 16; Layout.preferredHeight: 24; sourceSize.width: 32; sourceSize.height: 48 }
        PText { visible: !bar.subpage; text: "Porta"; size: 18; weight: 650; font.letterSpacing: -0.36 }
        PortaIconButton { visible: bar.subpage; iconName: "back"; tip: qsTr("Back"); onClicked: bar.backRequested() }
        PText { visible: bar.subpage; text: bar.pageTitle; weight: 600 }
        Item { Layout.fillWidth: true }
        Button {
            id:localButton
            visible: !bar.settings && !bar.subpage
            implicitHeight: 36; implicitWidth: localLabel.implicitWidth+20
            padding: 10; topInset: 0; bottomInset: 0
            onClicked: bar.settingsRequested()
            contentItem: Row {
                id: localLabel; spacing: 8
                SmallDoor { width: 14; height: 20; mode: bar.hosting?"lit":"off"; anchors.verticalCenter: parent.verticalCenter }
                PText { visible: bar.width>400; text: bar.computerName; size: 13; weight: 600; anchors.verticalCenter: parent.verticalCenter }
                PText { visible: bar.width>720; text: bar.hosting ? qsTr("Accepts connections") : qsTr("Not accepting connections"); size: 13; color: Porta.ink3; anchors.verticalCenter: parent.verticalCenter }
            }
            background: Rectangle { radius: 11; color: localButton.hovered?Porta.tile2:"transparent" }
        }
        PortaIconButton { iconName: "add"; tip: qsTr("Add device"); onClicked: bar.addRequested() }
        PortaIconButton { iconName: "settings"; tip: qsTr("Settings"); onClicked: bar.settingsRequested() }
    }
}
