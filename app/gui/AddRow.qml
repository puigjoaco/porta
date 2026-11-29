import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import PortaTheme 1.0

// "Agregar por nombre o IP": a separate group below the list (Ctrl+N).
ItemDelegate {
    id: row

    implicitHeight: 60
    padding: 0
    horizontalPadding: 0
    verticalPadding: 0
    topInset: 0
    bottomInset: 0
    leftInset: 0
    rightInset: 0
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    Accessible.role: Accessible.Button
    Accessible.name: label.text

    Keys.onReturnPressed: clicked()
    Keys.onEnterPressed: clicked()
    Keys.onSpacePressed: clicked()

    background: Item {
        Rectangle {
            anchors.fill: parent
            radius: Porta.radiusGroup
            color: Porta.surfaceContainer
        }
        Rectangle {
            anchors.fill: parent
            radius: Porta.radiusGroup
            color: Porta.surfaceText
            opacity: row.down ? 0.10 : (row.hovered || row.visualFocus ? 0.08 : 0)
        }
        Rectangle {
            anchors.fill: parent
            anchors.margins: -4
            radius: Porta.radiusGroup + 4
            color: "transparent"
            border.width: 2
            border.color: Porta.primary
            visible: row.visualFocus
        }
    }

    contentItem: RowLayout {
        spacing: 16

        Rectangle {
            Layout.leftMargin: 16
            Layout.preferredWidth: 44
            Layout.preferredHeight: 44
            radius: Porta.radiusTile
            color: Porta.surfaceContainer
            border.width: 1.5
            border.color: Porta.outlineVariant

            PIcon {
                anchors.centerIn: parent
                glyph: "add"
                color: Porta.surfaceTextVariant
            }
        }

        PText {
            id: label
            Layout.fillWidth: true
            Layout.rightMargin: 12
            text: qsTr("Add by name or IP")
            size: 16
            lineHeightPx: 24
            weight: 500
            elide: Text.ElideRight
        }
    }
}
