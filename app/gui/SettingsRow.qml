import QtQuick
import QtQuick.Layouts

import PortaTheme 1.0

// Grouped settings row: surface_container, 16 px outer and 4 px inner corners,
// min height 56. Put the control (select, switch, ...) as the row's child.
Item {
    id: row

    property string iconName: ""
    property string label
    property string description
    property int labelInset: iconName!==""?48:18
    property bool first: false
    property bool last: false
    property bool emphasized: false
    default property alias control: controlSlot.data

    implicitHeight: Math.max(60, labels.implicitHeight + 20)
    Layout.fillWidth: true

    Rectangle {
        anchors.fill: parent
        color: Porta.tile2
        topLeftRadius: row.first ? Porta.radiusGroup : Porta.radiusSmall
        topRightRadius: row.first ? Porta.radiusGroup : Porta.radiusSmall
        bottomLeftRadius: row.last ? Porta.radiusGroup : Porta.radiusSmall
        bottomRightRadius: row.last ? Porta.radiusGroup : Porta.radiusSmall
    }

    PIcon { visible:row.iconName!=="";glyph:row.iconName;size:18;x:18;anchors.verticalCenter:parent.verticalCenter;color:Porta.ink2 }
    Rectangle {visible:!row.last;height:1;anchors.bottom:parent.bottom;anchors.left:parent.left;anchors.right:parent.right;color:Porta.ink4;z:1}
    Column {
        id: labels
        anchors.left: parent.left
        anchors.leftMargin: row.labelInset
        anchors.right: controlSlot.left
        anchors.rightMargin: 16
        anchors.verticalCenter: parent.verticalCenter

        PText {
            width: parent.width
            text: row.label
            size: 14.5
            lineHeightPx: 24
            weight: 570
            wrapMode: Text.Wrap
        }
        PText {
            width: parent.width
            visible: row.description !== ""
            text: row.description
            size: 12
            lineHeightPx: 17
            color: Porta.ink3
            wrapMode: Text.Wrap
        }
    }

    Item {
        id: controlSlot
        anchors.right: parent.right
        anchors.rightMargin: 18
        anchors.verticalCenter: parent.verticalCenter
        width: childrenRect.width
        height: childrenRect.height
    }
}
