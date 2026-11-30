import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PortaTheme 1.0

ItemDelegate {
    id: row
    required property var device
    property bool selected: false
    property bool blocked: false
    // Keyboard navigation from another row moves focus with the selection,
    // so Enter always activates the selected device.
    property bool followSelection: false
    onSelectedChanged: if (selected && followSelection) forceActiveFocus()
    signal navigate(int delta)
    signal chosen()
    signal actionRequested()
    signal menuRequested(Item anchor, bool atPointer)
    implicitHeight: 60
    padding: 12; topPadding:8; bottomPadding:8; rightPadding:10; topInset: 0; bottomInset: 0
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    Accessible.name: device.name + ", " + device.status
    Accessible.role: Accessible.ListItem
    Accessible.selected: selected
    onClicked: chosen()
    Keys.onUpPressed: row.navigate(-1)
    Keys.onDownPressed: row.navigate(1)
    Keys.onReturnPressed: if (rowButton.enabled) actionRequested()
    Keys.onEnterPressed: if (rowButton.enabled) actionRequested()
    Keys.onMenuPressed: menuRequested(row, false)
    TapHandler { acceptedButtons: Qt.LeftButton; onDoubleTapped: if(rowButton.enabled) row.actionRequested() }
    TapHandler { acceptedButtons: Qt.RightButton; onTapped: row.menuRequested(row, true) }
    background: Rectangle {
        radius: 14
        color: row.selected ? Porta.tile2 : row.hovered ? Porta.alpha(Porta.ink,0.035) : "transparent"
        border.width: row.selected || row.visualFocus ? 1 : 0
        border.color: row.visualFocus ? Porta.focus : Porta.edge2
    }
    contentItem: RowLayout {
        spacing: 13
        SmallDoor { Layout.preferredWidth: 30; Layout.preferredHeight: 40; mode: row.device.smallMode }
        ColumnLayout {
            spacing: 2; Layout.fillWidth: true
            PText { Layout.fillWidth: true; text: row.device.name; size: 14.5; lineHeightPx: 19; weight: 580; font.letterSpacing: -0.145; elide: Text.ElideRight }
            RowLayout {
                spacing: 6; Layout.fillWidth: true
                Rectangle {
                    Layout.preferredWidth: 6; Layout.preferredHeight: 6; radius: row.device.mode === "dashed" ? 1 : 3
                    color: row.device.mode === "off" || row.device.mode === "dashed" ? "transparent" : row.device.mode === "attn" ? Porta.attn : row.device.mode === "live" ? Porta.live : Porta.online
                    border.width: row.device.mode === "off" || row.device.mode === "dashed" ? 1.2 : 0; border.color: Porta.ink3
                }
                PText { Layout.fillWidth: true; text: row.device.status; size: 12.5; lineHeightPx: 16; color: row.device.mode === "attn" ? Porta.attnInk : row.device.mode === "live" ? Porta.live : Porta.ink2; elide: Text.ElideRight }
            }
        }
        Button {
            id: rowButton
            objectName: "deviceAction_" + row.device.key
            Keys.onUpPressed: row.navigate(-1)
            Keys.onDownPressed: row.navigate(1)
            visible: row.device.action !== ""
            enabled: !(row.blocked && row.device.actionKind === "go")
            text: row.device.action
            implicitHeight: 30; implicitWidth: contentItem.implicitWidth + 20
            padding: 12; topPadding: 0; bottomPadding: 0; topInset: 0; bottomInset: 0
            onClicked: row.actionRequested()
            contentItem: PText { text: rowButton.text; size: 12.5; weight: 600; color: rowButton.enabled ? (row.selected || rowButton.hovered ? Porta.ink : Porta.ink2) : Porta.ink3; horizontalAlignment: Text.AlignHCenter }
            background: Rectangle { radius: 9; color: row.selected || rowButton.hovered ? Porta.tile3 : "transparent" }
        }
    }
}
