import QtQuick
import QtQuick.Layouts
import PortaTheme 1.0
Image {
    property string mode: "lit"
    Layout.preferredWidth: 30; Layout.preferredHeight: 40
    width: 30; height: 40
    source: "qrc:/res/porta/v3/door/small/door-" + mode + "-" + (Porta.dark ? "dark" : "light") + ".svg"
    sourceSize.width: 92; sourceSize.height: 124
    fillMode: Image.PreserveAspectFit
    Accessible.ignored: true
    Image {
        anchors.fill: parent
        visible: parent.mode === "live"
        source: "qrc:/res/porta/v3/door/small/door-ring-live.svg"
        sourceSize.width: 92; sourceSize.height: 124
    }
}
