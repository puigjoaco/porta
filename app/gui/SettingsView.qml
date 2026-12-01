import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtCore
import QtQuick.Window
import StreamingPreferences 1.0
import PortaTheme 1.0

FocusScope {
    id: settingsPage
    objectName: qsTr("Settings")
    readonly property bool narrow: width<=720
    readonly property bool scrolled: page.contentY>0
    readonly property var host: window.hostController
    Settings { id: appearanceSettings; category:"appearance"; property string theme:"system" }
    Component.onCompleted: Porta.appearance=appearanceSettings.theme
    function save() { StreamingPreferences.save() }
    function revealFocus(flick, item) {
        var ancestor = item
        while (ancestor && ancestor !== flick.contentItem) ancestor = ancestor.parent
        if (!ancestor) return
        var rect = item.mapToItem(flick.contentItem, 0, 0)
        if (rect.y < flick.contentY) flick.contentY = Math.max(0, rect.y - 8)
        else if (rect.y + item.height > flick.contentY + flick.height)
            flick.contentY = Math.min(Math.max(0, flick.contentHeight - flick.height), rect.y + item.height - flick.height + 8)
    }
    function ensureFocusVisible() {
        var item = settingsPage.Window.window ? settingsPage.Window.window.activeFocusItem : null
        if (!item) return
        revealFocus(rightScroll, item)
        revealFocus(page, item)
    }
    Connections {
        target: settingsPage.Window.window
        function onActiveFocusItemChanged() { settingsPage.ensureFocusVisible() }
    }
    Flickable {
        id: page; objectName: "settingsOuterScroll"; anchors.fill:parent; clip:true
        contentWidth:width; contentHeight: settingsPage.narrow ? selfPanel.height+rightPanel.height+28 : height
        boundsBehavior:Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar {}
        Rectangle {
            id:selfPanel; x:settingsPage.narrow?12:16; width:settingsPage.narrow?page.width-24:360
            height: settingsPage.narrow ? 330 : page.height-16
            radius:24; color:Porta.tile; border.width:1; border.color:Porta.edge
            PortaButton { x:12; y:8; kind:"text"; text:"←  "+qsTr("Devices"); onClicked:window.goBack() }
            ColumnLayout {
                x:16; width:parent.width-32; y:settingsPage.narrow?58:Math.max(64,(parent.height-implicitHeight)/2+4); spacing:0
                Item {
                    Layout.fillWidth:true; Layout.preferredHeight:settingsPage.narrow?200:250
                    DeviceDoor { width:settingsPage.narrow?parent.width:360; height:parent.height; anchors.centerIn:parent; mode:settingsPage.host.incoming?"live":settingsPage.host.enabled?"open":"closed"; breathe:settingsPage.host.pending?"leak":"none" }
                }
                PText { Layout.fillWidth:true; Layout.topMargin:-14; text:settingsPage.host.computerName; size:settingsPage.narrow?28:32; lineHeightPx:35; font.letterSpacing:-1.28; weight:640; wrapMode:Text.Wrap; horizontalAlignment:Text.AlignHCenter }
                PText { Layout.fillWidth:true; Layout.topMargin:10; text: settingsPage.host.pending ? qsTr("Waiting for the password…") : settingsPage.host.incoming ? qsTr("Controlled by %1").arg(settingsPage.host.controllerName) : settingsPage.host.enabled ? qsTr("Accepts connections") : qsTr("Not accepting connections"); size:14; color:settingsPage.host.incoming?Porta.live:Porta.ink2; horizontalAlignment:Text.AlignHCenter; wrapMode:Text.Wrap }
            }
        }
        Rectangle {
            id:rightPanel; x:settingsPage.narrow?12:388; y:settingsPage.narrow?selfPanel.height+12:0
            width:settingsPage.narrow?page.width-24:page.width-404
            height:settingsPage.narrow?column.implicitHeight+40:page.height-16
            radius:24; color:Porta.hero; border.width:1; border.color:Porta.edge
            Flickable {
                id: rightScroll; objectName: "settingsInnerScroll"
                anchors.fill:parent; clip:true; contentWidth:width; contentHeight:column.implicitHeight+60
                boundsBehavior:Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}
                ColumnLayout {
                    id:column; width:Math.min(620,parent.width-(settingsPage.narrow?28:64)); x:(parent.width-width)/2; y:settingsPage.narrow?20:30; spacing:28
                    PText { visible:!settingsPage.narrow; text:qsTr("Settings"); size:34; lineHeightPx:40; weight:640; font.letterSpacing:-1.36; Layout.bottomMargin:1 }
                    ColumnLayout {
                        Layout.fillWidth:true; spacing:0
                        SettingsRow {
                            label:qsTr("Allow connections to this computer"); first:true; last:true
                            PortaSwitch { checked:settingsPage.host.enabled; pending:settingsPage.host.pending; enabled:!pending && settingsPage.host.installed; Accessible.name:qsTr("Allow connections to this computer"); onToggled:settingsPage.host.setEnabled(checked) }
                        }
                        PText { visible:settingsPage.host.error!==""; text:settingsPage.host.error; Layout.fillWidth:true; wrapMode:Text.Wrap; color:Porta.attnInk; topPadding:8 }
                        ColumnLayout {
                            visible:settingsPage.host.enabled; Layout.fillWidth:true; Layout.topMargin:14; spacing:6
                            PText { text:qsTr("Linked devices"); size:13; weight:600; color:Porta.ink2; Layout.bottomMargin:2 }
                            Repeater {
                                model:settingsPage.host.linkedClients
                                RowLayout {
                                    required property var modelData
                                    Layout.fillWidth:true; spacing:12
                                    SmallDoor { Layout.preferredWidth:21; Layout.preferredHeight:28; mode:"lit" }
                                    PText { Layout.fillWidth:true; text:modelData.name; elide:Text.ElideRight }
                                    PortaButton { objectName:"removeLinkedClient"; text:qsTr("Remove"); kind:"text"; enabled:!settingsPage.host.pending; onClicked:settingsPage.host.removeClient(modelData.uuid) }
                                }
                            }
                        }
                    }
                    ColumnLayout {
                        Layout.fillWidth:true; spacing:0
                        SettingsRow { iconName:"mic"; label:qsTr("Microphone"); description:qsTr("Ctrl+Alt+Shift+B in the session"); first:true; PortaSwitch { checked:StreamingPreferences.microphone; Accessible.name:qsTr("Microphone"); onToggled:{ StreamingPreferences.microphone=checked; settingsPage.save() } } }
                        SettingsRow { iconName:"camera"; label:qsTr("Camera"); description:qsTr("Ctrl+Alt+Shift+W in the session"); PortaSwitch { checked:StreamingPreferences.camera; Accessible.name:qsTr("Camera"); onToggled:{ StreamingPreferences.camera=checked; settingsPage.save() } } }
                        SettingsRow {
                            labelInset:settingsPage.narrow?18:48; label:qsTr("Camera to use"); last:true; enabled:StreamingPreferences.camera; opacity:enabled?1:0.45
                            PortaSelect {
                                options: StreamingPreferences.cameraDevices()
                                currentValue:StreamingPreferences.cameraDevice
                                onActivated:function(value){ StreamingPreferences.cameraDevice=value; settingsPage.save() }
                                Accessible.name:qsTr("Camera to use")
                            }
                        }
                    }
                    ColumnLayout {
                        Layout.fillWidth:true; spacing:0
                        Rectangle {
                            Layout.fillWidth:true; implicitHeight:settingsPage.narrow?100:60; color:Porta.tile2; topLeftRadius:18; topRightRadius:18
                            PText { x:18; y:settingsPage.narrow?12:20; text:qsTr("When Porta opens"); size:14.5; weight:570 }
                            PortaSegments {
                                id:startup; x:settingsPage.narrow?14:parent.width-width-18; y:settingsPage.narrow?46:11
                                readonly property var paired: { var h=window.homeView(); return h&&h.pairedComputers?h.pairedComputers():[] }
                                options: { var list=[{text:qsTr("Show devices"),value:""}]; if(paired.length) list.push({text:qsTr("Connect to %1").arg(paired[0].name),value:paired[0].uuid}); return list }
                                currentValue:StreamingPreferences.startupHost
                                onActivated:function(value){StreamingPreferences.startupHost=value;settingsPage.save()}
                            }
                        }
                        SettingsRow { label:qsTr("Picture quality"); PortaSelect { options:[{text:qsTr("Automatic"),value:true},{text:qsTr("Custom"),value:false}]; currentValue:StreamingPreferences.autoAdjustBitrate; onActivated:function(value){ if(value){StreamingPreferences.autoAdjustBitrate=true;settingsPage.save()}else stackView.push("qrc:/gui/AdvancedSettingsView.qml") } } }
                        SettingsRow {
                            label:qsTr("Appearance"); last:true
                            PortaSegments { options:[{text:qsTr("System"),value:"system"},{text:qsTr("Light"),value:"light"},{text:qsTr("Dark"),value:"dark"}]; currentValue:appearanceSettings.theme; onActivated:function(value){appearanceSettings.theme=value;Porta.appearance=value} }
                        }
                    }
                    ItemDelegate {
                        id:advanced;Layout.fillWidth:true;implicitHeight:60;padding:18;hoverEnabled:true
                        onClicked:stackView.push("qrc:/gui/AdvancedSettingsView.qml")
                        contentItem:RowLayout { PText {Layout.fillWidth:true;text:qsTr("Advanced");size:14.5;weight:570} PText {text:"›";color:Porta.ink3;size:20} }
                        background:Rectangle {radius:18;color:advanced.hovered?Porta.tile3:Porta.tile2;border.width:advanced.visualFocus?2:0;border.color:Porta.focus}
                    }
                    PortaButton { objectName:"settingsLicenses"; Layout.alignment:Qt.AlignHCenter; text:qsTr("Licenses"); kind:"text"; onClicked:licenses.open() }
                }
            }
        }
    }
    LicensesDialog { id:licenses }
}
