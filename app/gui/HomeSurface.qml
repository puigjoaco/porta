import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PortaTheme 1.0

FocusScope {
    id: home
    property var devices: []
    property string selectedKey: ""
    property bool blocked: false
    property string controllerName: ""
    readonly property bool narrow: width <= 720
    readonly property var filtered: devices.filter(function(d) { return normalized(d.name).indexOf(normalized(search.text)) >= 0 })
    readonly property var selected: {
        for (var i=0;i<filtered.length;i++) if (filtered[i].key === selectedKey) return filtered[i]
        return null
    }
    onFilteredChanged: {
        if (!filtered.some(function(d) { return d.key === home.selectedKey })) {
            selectedKey = filtered.length ? filtered[0].key : ""
        }
    }
    readonly property bool scrolled: page.contentY > 0
    property real selectionOffset:0
    onSelectedKeyChanged: if(!Porta.reducedMotion) selectionEnter.restart()
    NumberAnimation { id:selectionEnter;target:home;property:"selectionOffset";from:1;to:0;duration:450;easing.type:Easing.BezierSpline;easing.bezierCurve:[0.2,0.8,0.2,1,1,1] }
    // User selection only; discovery/filter reconciliation must not cancel startup.
    signal selectedDevice(string key)
    signal action(var device)
    signal addRequested()
    signal menuRequested(var device, Item anchor, bool atPointer)
    function normalized(s) { return s.normalize("NFD").replace(/[\u0300-\u036f]/g, "").toLowerCase() }
    function choose(d) { selectedKey=d.key; selectedDevice(d.key); if(narrow) page.contentY=0 }
    property bool rowKeyboardNavigation: false
    function move(delta) {
        if (!filtered.length) return
        var i=filtered.findIndex(function(d) {return d.key===home.selectedKey})
        choose(filtered[Math.max(0,Math.min(filtered.length-1,i+delta))])
    }
    function activate() { if (selected && !(blocked && selected.actionKind === "go")) action(selected) }
    // Opening geometry is mapped before the StackView hides the home surface.
    function openingRect(target) {
        var p=heroDoor.mapToItem(null,heroDoor.ox,heroDoor.ot)
        return {x:p.x,y:p.y,width:heroDoor.ow,height:heroDoor.ofl-heroDoor.ot}
    }
    Keys.onUpPressed: move(-1)
    Keys.onDownPressed: move(1)
    Keys.onReturnPressed: activate()
    Keys.onEnterPressed: activate()
    Flickable {
        id: page; anchors.fill: parent
        contentWidth: width
        contentHeight: narrow ? heroPanel.height + listPanel.height + 28 : height
        boundsBehavior: Flickable.StopAtBounds
        clip: true
        ScrollBar.vertical: ScrollBar { policy: home.narrow ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff }
        Rectangle {
            id: listPanel
            x: home.narrow ? 12 : 16
            y: home.narrow ? heroPanel.height + 12 : 0
            width: home.narrow ? page.width-24 : 360
            height: home.narrow ? Math.max(300,rows.implicitHeight+24) : page.height-16
            radius: 24; color: Porta.tile; border.width: 1; border.color: Porta.edge
            ScrollView {
                anchors.fill: parent; anchors.margins: 12
                clip: true
                contentWidth: availableWidth
                ColumnLayout {
                    id: rows; width: parent.width; spacing: 0
                    TextField {
                        id: search
                        objectName: "searchDevices"
                        Layout.fillWidth: true; implicitHeight: 42
                        placeholderText: qsTr("Search")
                        leftPadding: 44; rightPadding: 14
                        font.family: Porta.fontFamily; font.pixelSize: 15
                        color: Porta.ink; placeholderTextColor: Porta.ink3
                        selectByMouse: true
                        onTextEdited: home.selectedDevice(home.selectedKey)
                        Accessible.name: placeholderText
                        background: Rectangle { radius: 12; color: Porta.tile2; border.width: search.activeFocus ? 1.5 : 0; border.color: Porta.focus }
                        PIcon { x: 14; anchors.verticalCenter: parent.verticalCenter; glyph: "search"; size: 16; color: Porta.ink3 }
                        Keys.onUpPressed: home.move(-1)
                        Keys.onDownPressed: home.move(1)
                        Keys.onReturnPressed: home.activate()
                        Keys.onEnterPressed: home.activate()
                    }
                    Repeater {
                        model: [qsTr("Computers"),qsTr("Phones")]
                        delegate: ColumnLayout {
                            required property int index
                            required property string modelData
                            readonly property var groupDevices: home.filtered.filter(function(d) { return !!d.phone === (index === 1) })
                            Layout.fillWidth: true; spacing: 0
                            visible: groupDevices.length>0 || (index===0 && home.devices.length===0)
                            PText { Layout.fillWidth: true; text: modelData; size: 12.5; lineHeightPx: 17; weight: 600; color: Porta.ink3; topPadding: 16; bottomPadding: 8; leftPadding: 10 }
                            Repeater {
                                model: groupDevices
                                PcRow {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    objectName: "deviceRow_" + device.key
                                    followSelection: home.rowKeyboardNavigation
                                    onNavigate: delta => { home.rowKeyboardNavigation = true; home.move(delta); home.rowKeyboardNavigation = false }
                                    device: modelData; selected: home.selected && home.selected.key===device.key; blocked: home.blocked
                                    onChosen: home.choose(device)
                                    onActionRequested: { home.choose(device); home.action(device) }
                                    onMenuRequested: (anchor,atPointer)=>home.menuRequested(device,anchor,atPointer)
                                }
                            }
                        }
                    }
                    PText { visible: home.filtered.length===0 && home.devices.length>0; Layout.fillWidth: true; text: qsTr("Nothing matching “%1”").arg(search.text); color: Porta.ink3; padding: 24; wrapMode: Text.Wrap }
                    Repeater {
                        model: home.devices.length===0 ? 4 : 0
                        RowLayout {
                            Layout.fillWidth: true; Layout.preferredHeight: 68; Layout.leftMargin: 10; spacing: 14
                            SmallDoor { mode: "dashed" }
                            ColumnLayout {
                                Layout.fillWidth: true; spacing: 8
                                Repeater {
                                    model:[0.6,0.38]
                                    Item {
                                        required property real modelData
                                        Layout.fillWidth:true; Layout.preferredHeight:9
                                        Rectangle {
                                            width:parent.width*parent.modelData; height:9; radius:5; color:Porta.ink4; clip:true
                                            Rectangle {
                                                width:parent.width; height:parent.height
                                                gradient:Gradient { orientation:Gradient.Horizontal; GradientStop{position:0;color:"transparent"} GradientStop{position:0.5;color:Porta.ink4} GradientStop{position:1;color:"transparent"} }
                                                objectName:"skeletonShimmer"
                                                property real travel:0
                                                x:-width+travel*width*2
                                                visible:!Porta.reducedMotion
                                                NumberAnimation on travel { from:0;to:1;duration:1600;loops:Animation.Infinite;running:home.visible&&!Porta.reducedMotion }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        Rectangle {
            id: heroPanel
            x: home.narrow ? 12 : 388; y: 0
            width: home.narrow ? page.width-24 : page.width-404
            height: home.narrow ? heroContent.implicitHeight+36 : page.height-16
            radius: 24; color: Porta.hero; border.width: 1; border.color: Porta.edge
            Flickable {
                anchors.fill: parent
                contentWidth: width; contentHeight: Math.max(height,heroContent.implicitHeight+52)
                boundsBehavior: Flickable.StopAtBounds
                ColumnLayout {
                    id: heroContent
                    width: Math.min(480,parent.width-(home.narrow?32:56))
                    x: (parent.width-width)/2
                    y: (home.narrow ? 14 : Math.max(24,(parent.height-implicitHeight)/2))+home.selectionOffset*6
                    opacity:1-home.selectionOffset
                    spacing: 0
                    DeviceDoor {
                        id: heroDoor
                        Layout.alignment: Qt.AlignHCenter
                        Layout.preferredWidth: Math.min(460,heroContent.width)
                        Layout.preferredHeight: home.narrow ? 200 : 318
                        deviceKey: home.selected ? home.selected.key : ""
                        mode: home.selected ? (home.blocked && home.selected.actionKind==="go" ? "dim" : home.selected.mode) : "search"
                    }
                    PText {
                        Layout.fillWidth: true; Layout.topMargin: home.narrow ? -14 : -18
                        text: home.selected ? home.selected.name : qsTr("Looking for your devices")
                        size: !home.selected ? (home.narrow?28:38) : home.selected.name.length>18 ? (home.narrow?28:38) : (home.narrow?42:56)
                        lineHeightPx: size*(home.selected && home.selected.name.length<=18?1.02:1.08); weight: 640; font.letterSpacing: -size*(!home.selected || home.selected.name.length>18 ? 0.035 : 0.045)
                        horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap
                        Accessible.role: Accessible.Heading
                    }
                    RowLayout {
                        Layout.alignment: Qt.AlignHCenter; Layout.topMargin: 10; spacing: 6
                        visible: !!home.selected
                        Rectangle { Layout.preferredWidth: 7; Layout.preferredHeight: 7; radius: 4; color: !home.selected ? "transparent" : home.selected.mode === "live" ? Porta.live : home.selected.mode === "attn" ? Porta.attn : home.selected.mode === "off" || home.selected.mode === "dashed" ? "transparent" : Porta.online; border.width: home.selected && (home.selected.mode === "off" || home.selected.mode === "dashed") ? 1.4 : 0; border.color: Porta.ink3 }
                        PText { text: home.selected ? home.selected.status : ""; size: 14.5; color: home.selected && home.selected.mode==="live" ? Porta.live : home.selected && home.selected.mode==="attn" ? Porta.attnInk : Porta.ink2 }
                    }
                    PText { visible: !home.selected; Layout.fillWidth: true; Layout.topMargin: 10; text: qsTr("Open Porta on your other computer or phone and it will appear here."); color: Porta.ink2; wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter }
                    Rectangle {
                        visible: home.selected && home.selected.mode === "attn"
                        Layout.fillWidth: true; Layout.maximumWidth: 400; Layout.alignment: Qt.AlignHCenter; Layout.topMargin: 16
                        implicitHeight: steps.implicitHeight+28; color: Porta.tile2; radius: 16; border.width: 1; border.color: Porta.edge
                        ColumnLayout {
                            id: steps; anchors.left: parent.left; anchors.right: parent.right; anchors.margins: 16; y: 14; spacing: 10
                            PText { visible:home.selected && !!home.selected.error; Layout.fillWidth:true; text:home.selected ? home.selected.error||"" : ""; color:Porta.attnInk; wrapMode:Text.Wrap }
                            Repeater {
                                model:2
                                RowLayout {
                                    required property int index
                                    Layout.fillWidth:true; spacing:10
                                    Rectangle {
                                        Layout.preferredWidth:22; Layout.preferredHeight:22; Layout.alignment:Qt.AlignTop; radius:11; color:Porta.attn
                                        PText { anchors.centerIn:parent; text:parent.parent.index+1; size:12; weight:700; color:"#271800" }
                                    }
                                    PText {
                                        Layout.fillWidth:true; size:home.narrow?13.5:14; lineHeightPx:21; wrapMode:Text.Wrap; color:Porta.ink2; font.variableAxes:({"opsz":14}); textFormat:Text.StyledText
                                        text:(index===0?qsTr("On %1, open <b>Settings › About phone</b> and tap <b>Build number</b> 7 times.").arg(home.selected ? home.selected.name : ""):qsTr("In <b>Developer options</b>, turn on <b>Wireless debugging</b>.")).replace(/<b>/g,"<font color=\""+Porta.ink+"\"><b>").replace(/<\/b>/g,"</b></font>")
                                    }
                                }
                            }
                        }
                    }
                    Rectangle {
                        visible: home.selected && home.selected.mode === "wait"
                        Layout.preferredWidth: 284; Layout.alignment: Qt.AlignHCenter; Layout.topMargin: 18; implicitHeight: 115; radius: 18; color: Porta.tile2; border.width: 1; border.color: Porta.edge2
                        Column {
                            x:16; y:14; width:parent.width-32; spacing:9
                            PText { text:qsTr("Allow debugging?"); weight:600; size:13.5; lineHeightPx:18 }
                            Row {
                                spacing:8
                                Rectangle { width:16; height:16; radius:4; color:Porta.acc; PText{anchors.centerIn:parent;text:"✓";size:11;weight:700;color:Porta.accInk} }
                                PText { text:qsTr("Always allow from this computer"); size:12.5; lineHeightPx:16; color:Porta.ink2 }
                            }
                            Row {
                                anchors.right:parent.right; spacing:16
                                PText { text:qsTr("Cancel"); size:12.5; weight:600; color:Porta.ink2; topPadding:5; bottomPadding:5; leftPadding:8; rightPadding:8 }
                                Rectangle {
                                    width:allowLabel.implicitWidth+16; height:27; radius:8; color:"transparent"; border.width:2; border.color:Porta.acc
                                    PText {id:allowLabel; anchors.centerIn:parent; text:qsTr("Allow"); size:12.5; weight:600}
                                    Rectangle {
                                        property real pulse:0
                                        anchors.fill:parent; anchors.margins:-pulse*3; radius:8+pulse*3; color:"transparent"; border.width:2; border.color:Porta.alpha(Porta.acc,1-0.75*pulse)
                                        SequentialAnimation on pulse {running:home.visible&&!Porta.reducedMotion;loops:Animation.Infinite;NumberAnimation{to:1;duration:900;easing.type:Easing.InOutSine}NumberAnimation{to:0;duration:900;easing.type:Easing.InOutSine}}
                                    }
                                }
                            }
                        }
                    }
                    PortaButton {
                        id: heroAction
                        Layout.alignment: Qt.AlignHCenter; Layout.fillWidth: home.narrow; Layout.topMargin: home.selected && home.selected.mode==="attn" ? 16 : 24
                        size: "large"
                        iconName:home.selected && home.selected.mode==="attn" ? "refresh" : ""
                        visible: !home.selected || home.selected.action !== ""
                        text: home.selected ? (home.selected.mode==="attn" ? qsTr("Check again") : home.selected.action) : qsTr("Add device")
                        kind: home.selected ? home.selected.actionKind : "solid"
                        enabled: !(home.blocked && home.selected && home.selected.actionKind==="go")
                        onClicked: home.selected ? home.activate() : home.addRequested()
                    }
                    PText { visible: home.blocked && home.selected && home.selected.actionKind==="go"; Layout.fillWidth: true; Layout.topMargin: 16; text: qsTr("Disconnect %1 to connect to another device.").arg(home.controllerName); color: Porta.live; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap }
                    PText { visible: !!home.selected && home.selected.mode==="wait"; Layout.fillWidth: true; Layout.topMargin: 12; text: qsTr("Tap Allow on %1.").arg(home.selected ? home.selected.name : ""); color: Porta.ink2; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap }
                    PText { Layout.alignment: Qt.AlignHCenter; Layout.topMargin: 16; visible: home.selected && !!home.selected.lastUsedText; text: home.selected ? qsTr("Last connection · %1").arg(home.selected.lastUsedText || "") : ""; size: 13; color: Porta.ink3 }
                }
            }
        }
    }
}
