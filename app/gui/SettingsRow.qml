import QtQuick
import QtQuick.Layouts

import PortaTheme 1.0

// Grouped settings row: surface_container, 16 px outer and 4 px inner corners,
// min height 56. Put the control (select, switch, ...) as the row's child.
Item {
    id: row

    property string label
    property string description
    property bool first: false
    property bool last: false
    property bool emphasized: false
    default property alias control: controlSlot.data

    implicitHeight: Math.max(56, labels.implicitHeight + 16)
    Layout.fillWidth: true

    Rectangle {
        anchors.fill: parent
        color: Porta.surfaceContainer
        topLeftRadius: row.first ? Porta.radiusGroup : Porta.radiusSmall
        topRightRadius: row.first ? Porta.radiusGroup : Porta.radiusSmall
        bottomLeftRadius: row.last ? Porta.radiusGroup : Porta.radiusSmall
        bottomRightRadius: row.last ? Porta.radiusGroup : Porta.radiusSmall
    }

    Column {
        id: labels
        anchors.left: parent.left
        anchors.leftMargin: 16
        anchors.right: controlSlot.left
        anchors.rightMargin: 16
        anchors.verticalCenter: parent.verticalCenter

        PText {
            width: parent.width
            text: row.label
            size: 16
            lineHeightPx: 24
            weight: row.emphasized ? 500 : 400
            wrapMode: Text.Wrap
        }
        PText {
            width: parent.width
            visible: row.description !== ""
            text: row.description
            color: Porta.surfaceTextVariant
            wrapMode: Text.Wrap
        }
    }

    Item {
        id: controlSlot
        anchors.right: parent.right
        anchors.rightMargin: 12
        anchors.verticalCenter: parent.verticalCenter
        width: childrenRect.width
        height: childrenRect.height
    }
}
