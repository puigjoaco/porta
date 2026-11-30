import QtQuick
import QtQuick.Controls
import PortaTheme 1.0
Switch {
    id: control
    property bool pending: false
    padding: 0; spacing: 0
    implicitWidth: 50; implicitHeight: 30
    opacity: enabled ? 1 : 0.45
    focusPolicy: Qt.StrongFocus
    function activate() { if (enabled && !pending) { toggle(); toggled() } }
    Keys.onReturnPressed: activate()
    Keys.onEnterPressed: activate()
    indicator: Rectangle {
        implicitWidth: 50; implicitHeight: 30; radius: 15
        color: control.checked ? Porta.acc : Porta.dark ? Porta.tile3 : "#D9D9DD"
        border.width: 1; border.color: Porta.edge2
        Rectangle {
            width: 24; height: 24; radius: 12; y: 3
            x: control.pending ? 13 : control.checked ? 23 : 3
            color: "white"
            Behavior on x { NumberAnimation { duration: Porta.reducedMotion ? 0 : 300; easing.type: Easing.BezierSpline; easing.bezierCurve: [0.2,0.8,0.2,1,1,1] } }
            PortaSpinner { visible: control.pending; size: 14; anchors.centerIn: parent; color: "#808080" }
        }
        Rectangle { visible: control.visualFocus; anchors.fill: parent; anchors.margins: -4; radius: 19; color: "transparent"; border.width: 2; border.color: Porta.focus }
    }
    contentItem: Item {}
}
