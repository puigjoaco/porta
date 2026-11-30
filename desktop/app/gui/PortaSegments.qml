import QtQuick
import QtQuick.Controls
import PortaTheme 1.0
Rectangle {
    id: control
    property var options: []
    property var currentValue
    signal activated(var value)
    implicitWidth: choices.implicitWidth+6; implicitHeight: 38
    radius: 12; color: Porta.dark?Porta.tile3:"#E2E2E5"
    Row {
        id: choices; x:3; y:3; spacing: 2
        Repeater {
            model: control.options
            Button {
                id:option
                Accessible.role:Accessible.RadioButton
                Accessible.checked:selected
                required property var modelData
                readonly property bool selected: modelData.value===control.currentValue
                implicitWidth: label.implicitWidth+26; implicitHeight:32; padding:0; topInset:0; bottomInset:0
                onClicked: control.activated(modelData.value)
                contentItem: PText { id: label; text: option.modelData.text; size:13; weight:560; color: option.selected?Porta.bg:Porta.ink2; horizontalAlignment:Text.AlignHCenter }
                background: Rectangle { radius:9; color: option.selected?Porta.ink:"transparent"; border.width:option.visualFocus?2:0; border.color:Porta.focus }
            }
        }
    }
}
