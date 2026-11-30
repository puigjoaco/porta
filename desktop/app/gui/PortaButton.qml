import QtQuick
import QtQuick.Controls
import PortaTheme 1.0

Button {
    id: control
    property string kind: "solid"
    property string size: "normal"
    property string iconName: ""
    property bool busy: false
    property bool elevated: false
    readonly property bool isText: kind === "text" || kind === "textError"
    readonly property bool go: kind === "go"
    readonly property color fillColor: !enabled ? Porta.tile3 : go ? (hovered ? Porta.accHi : Porta.acc) : kind === "live" ? Porta.liveBtn : isText ? "transparent" : kind === "ghost" ? Porta.tile2 : Porta.solid
    readonly property color labelColor: !enabled ? Porta.ink3 : go ? Porta.accInk : kind === "live" ? "white" : isText || kind === "ghost" ? Porta.ink : Porta.solidInk
    implicitHeight: size === "small" ? 30 : size === "large" ? 52 : 48
    implicitWidth: Math.max(size === "large" ? 220 : 0, row.implicitWidth + leftPadding + rightPadding)
    leftPadding: size === "small" ? 10 : 24
    rightPadding: leftPadding
    topPadding: 0; bottomPadding: 0
    topInset: 0; bottomInset: 0; leftInset: 0; rightInset: 0
    focusPolicy: Qt.StrongFocus
    hoverEnabled: true
    scale: down ? 0.97 : 1
    Behavior on scale { NumberAnimation { duration: Porta.reducedMotion ? 0 : 180 } }
    Keys.onReturnPressed: if (enabled) clicked()
    Keys.onEnterPressed: if (enabled) clicked()
    contentItem: Item {
        implicitWidth: row.implicitWidth; implicitHeight: row.implicitHeight
        Row {
            id: row; anchors.centerIn: parent; spacing: 10
            PortaSpinner { visible: control.busy; size: 18; color: control.labelColor; anchors.verticalCenter: parent.verticalCenter }
            PIcon { visible: !control.busy && control.iconName !== ""; glyph: control.iconName; size: 19; color: control.labelColor; anchors.verticalCenter: parent.verticalCenter }
            PText { text: control.text; weight: control.size === "small" ? 600 : 630; size: control.size === "small" ? 12.5 : 16; color: control.labelColor; anchors.verticalCenter: parent.verticalCenter }
            PText { visible: control.go; text: "→"; size: 20; color: control.labelColor; anchors.verticalCenter: parent.verticalCenter }
        }
    }
    background: Rectangle {
        Image { visible:control.go&&control.enabled;z:-1;x:-32;y:4;width:parent.width+64;height:100;source:"qrc:/res/porta/v3/light/halo-warm.png";opacity:Porta.dark?0.6:0.3 }
        radius: control.size === "small" ? 9 : 16
        color: control.fillColor
        border.width: control.kind === "ghost" ? 1 : 0; border.color: Porta.edge2
        Behavior on color { ColorAnimation { duration: Porta.reducedMotion ? 0 : 200 } }
        Rectangle { visible: control.visualFocus; anchors.fill: parent; anchors.margins: -4; radius: parent.radius + 4; color: "transparent"; border.width: 2; border.color: Porta.focus }
        Rectangle { visible: control.go && control.enabled; x: 14; y: 1; width: parent.width - 28; height: 1; color: "#59FFFFFF" }
    }
}
