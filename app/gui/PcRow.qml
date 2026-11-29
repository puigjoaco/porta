import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import PortaTheme 1.0

// One computer in the home list (grouped row, min height 72).
// The whole row is the primary button; trailing buttons stop the click.
ItemDelegate {
    id: row

    // Row data
    property string name
    property bool online
    property bool paired
    property bool statusUnknown
    property bool waking
    property bool wakeable
    property int route
    property double lastUsed
    property bool firstRun: false

    // Grouping
    property bool firstInGroup: false
    property bool lastInGroup: false
    property bool wideEnough: true

    signal primaryAction()
    signal pairRequested()
    signal wakeRequested()
    signal menuRequested(Item anchor, bool atPointer)
    signal renameRequested()
    signal removeRequested()

    readonly property bool dimmed: !online && !statusUnknown && !waking
    readonly property string statusKind: {
        if (statusUnknown) return "refreshing"
        if (waking) return "waking"
        if (!online) return "offline"
        if (!paired) return firstRun ? "found" : "unpaired"
        return "online"
    }
    readonly property string subtitle: {
        switch (statusKind) {
        case "refreshing": return qsTr("Refreshing")
        case "waking": return qsTr("Waking up…")
        case "offline": return qsTr("Offline") + " · " + Porta.lastUsedText(lastUsed)
        case "unpaired": return qsTr("Not paired")
        case "found": return Porta.routeText(route)
        default:
            var routeText = Porta.routeText(route)
            return (routeText ? routeText + " · " : "") + Porta.lastUsedText(lastUsed)
        }
    }

    implicitHeight: Math.max(72, labels.implicitHeight + 24)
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
    Accessible.name: {
        var parts = [name]
        if (statusKind === "online") {
            parts.push(qsTr("Online"))
            if (Porta.routeText(route)) parts.push(Porta.routeText(route))
            parts.push(lastUsed > 0 ? qsTr("used %1").arg(Porta.lastUsedText(lastUsed)) : Porta.lastUsedText(lastUsed))
        }
        else {
            parts.push(subtitle)
        }
        return parts.join(", ")
    }

    ToolTip.text: name
    ToolTip.delay: 1000
    ToolTip.timeout: 5000
    ToolTip.visible: hovered && nameLabel.truncated

    onClicked: primaryAction()
    Keys.onReturnPressed: primaryAction()
    Keys.onEnterPressed: primaryAction()
    Keys.onSpacePressed: primaryAction()
    Keys.onMenuPressed: menuRequested(moreButton, false)
    Keys.onPressed: (event) => {
        if (event.key === Qt.Key_F10 && (event.modifiers & Qt.ShiftModifier)) {
            menuRequested(moreButton, false)
            event.accepted = true
        }
        else if (event.key === Qt.Key_F2) {
            renameRequested()
            event.accepted = true
        }
        else if (event.key === Qt.Key_Delete) {
            removeRequested()
            event.accepted = true
        }
    }

    TapHandler {
        acceptedButtons: Qt.RightButton
        onTapped: (eventPoint) => row.menuRequested(row, true)
    }

    background: Item {
        Rectangle {
            id: fill
            anchors.fill: parent
            color: Porta.surfaceContainer
            topLeftRadius: row.firstInGroup ? Porta.radiusGroup : Porta.radiusSmall
            topRightRadius: topLeftRadius
            bottomLeftRadius: row.lastInGroup ? Porta.radiusGroup : Porta.radiusSmall
            bottomRightRadius: bottomLeftRadius
        }
        Rectangle {
            anchors.fill: parent
            color: Porta.surfaceText
            opacity: row.down ? 0.10 : (row.hovered || row.visualFocus ? 0.08 : 0)
            topLeftRadius: fill.topLeftRadius
            topRightRadius: fill.topRightRadius
            bottomLeftRadius: fill.bottomLeftRadius
            bottomRightRadius: fill.bottomRightRadius
        }
        Rectangle {
            anchors.fill: parent
            anchors.margins: -4
            color: "transparent"
            border.width: 2
            border.color: Porta.primary
            visible: row.visualFocus
            topLeftRadius: fill.topLeftRadius + 4
            topRightRadius: fill.topRightRadius + 4
            bottomLeftRadius: fill.bottomLeftRadius + 4
            bottomRightRadius: fill.bottomRightRadius + 4
        }
    }

    contentItem: RowLayout {
        spacing: 16

        // Leading tile, labels: drawn at 38 % when the PC is offline.
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 16
            Layout.topMargin: 12
            Layout.bottomMargin: 12
            spacing: 16
            opacity: row.dimmed ? 0.38 : 1

            Rectangle {
                Layout.preferredWidth: 44
                Layout.preferredHeight: 44
                Layout.alignment: Qt.AlignVCenter
                radius: Porta.radiusTile
                color: Porta.tertiaryContainer

                PIcon {
                    anchors.centerIn: parent
                    glyph: "desktop"
                    color: Porta.tertiaryContainerContent
                }
            }

            ColumnLayout {
                id: labels
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignVCenter
                spacing: 0

                PText {
                    id: nameLabel
                    Layout.fillWidth: true
                    text: row.name
                    size: 16
                    lineHeightPx: 24
                    weight: 500
                    wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                    maximumLineCount: 2
                    elide: Text.ElideRight
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6

                    Item {
                        Layout.preferredWidth: row.statusKind === "refreshing" || row.statusKind === "waking" ? 12 : 8
                        Layout.preferredHeight: 20

                        PortaSpinner {
                            visible: row.statusKind === "refreshing" || row.statusKind === "waking"
                            size: 12
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        Rectangle {
                            visible: !(row.statusKind === "refreshing" || row.statusKind === "waking")
                            width: 8
                            height: 8
                            radius: 4
                            anchors.verticalCenter: parent.verticalCenter
                            color: row.statusKind === "offline" ? "transparent"
                                 : (row.statusKind === "unpaired" ? Porta.warning : Porta.online)
                            border.width: row.statusKind === "offline" ? 1.5 : 0
                            border.color: Porta.outline
                        }
                    }

                    PText {
                        Layout.fillWidth: true
                        text: row.subtitle
                        color: Porta.surfaceTextVariant
                        elide: Text.ElideRight
                        maximumLineCount: 1
                    }
                }
            }
        }

        // Trailing buttons keep full opacity.
        RowLayout {
            Layout.rightMargin: 8
            Layout.alignment: Qt.AlignVCenter
            spacing: 4

            PortaButton {
                visible: row.statusKind === "online" && row.wideEnough && (row.hovered || row.activeFocus || hovered)
                kind: "filled"
                size: "small"
                text: qsTr("Connect")
                focusPolicy: Qt.NoFocus
                onClicked: row.primaryAction()
            }
            PortaButton {
                visible: row.online && !row.paired && !row.statusUnknown
                kind: "tonal"
                size: "small"
                text: qsTr("Pair")
                focusPolicy: Qt.NoFocus
                onClicked: row.pairRequested()
            }
            PortaIconButton {
                visible: row.statusKind === "offline" && row.wakeable
                iconName: "power"
                tip: qsTr("Turn on %1").arg(row.name)
                focusPolicy: Qt.NoFocus
                onClicked: row.wakeRequested()
            }
            PortaIconButton {
                id: moreButton
                iconName: "more"
                tip: qsTr("More options")
                focusPolicy: Qt.NoFocus
                onClicked: row.menuRequested(moreButton, false)
            }
        }
    }
}
