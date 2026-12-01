import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import ComputerModel 1.0
import ComputerManager 1.0
import StreamingPreferences 1.0
import SystemProperties 1.0
import SdlGamepadKeyNavigation 1.0
import PortaTheme 1.0
import PhoneManager 1.0

// Home: the list of computers. Clicking an online paired computer opens its
// desktop; that is the only path (besides the opt-in startup setting) that
// starts a stream.
FocusScope {
    id: pcView

    property ComputerModel computerModel: createModel()
    readonly property bool scrolled: surface.scrolled
    property bool hasPairedComputer: false
    readonly property bool firstRun: !StreamingPreferences.hasPaired && !hasPairedComputer
    property bool startupHandled: false

    objectName: ""
    focus: true

    function createModel()
    {
        var model = Qt.createQmlObject('import ComputerModel 1.0; ComputerModel {}', pcView, '')
        model.initialize(ComputerManager)
        model.wakeTimedOut.connect(function(name) {
            window.showSnackbar(qsTr("%1 didn't respond").arg(name), "", null)
        })
        return model
    }

    // Note: Any initialization done here that is critical for streaming must
    // also be done in CliStartStreamSegue.qml, since this code does not run
    // for command-line initiated streams.
    StackView.onActivated: {
        computerModel.refreshLastUsed()
        surface.forceActiveFocus()
        PhoneManager.startDiscovery()
        startupTimer.restart()
    }

    StackView.onDeactivating: {
        startupTimer.stop()
        PhoneManager.stopDiscovery()
    }

    // ---- Actions -------------------------------------------------------

    function openDesktop(index, name) {
        startupHandled = true
        var data = dataAt(index)
        if (!data) return
        window.portalOrigin = surface.openingRect(window.contentItem)
        stackView.push("qrc:/gui/DesktopSegue.qml", {
            computerIndex: index, computerUuid: data.uuid, computerName: name, computerModel: computerModel
        }, StackView.Immediate)
    }

    function openPairing(index, name, uuid) {
        startupHandled = true
        stackView.push("qrc:/gui/PairingView.qml", {
            "computerIndex": index, "computerName": name, "computerUuid": uuid, "computerModel": computerModel
        })
    }

    function openFailure(index, name, wakeable) {
        startupHandled = true
        var data = dataAt(index)
        if (!data) return
        stackView.push("qrc:/gui/DesktopSegue.qml", {
            computerIndex: index, computerUuid: data.uuid, computerName: name, computerModel: computerModel,
            initialFailure: "noResponse"
        })
    }

    function primaryAction(index, data) {
        startupHandled = true
        if (!data || window.hostController.incoming) return
        if (data.statusUnknown) {
            // Conectando waits for the status, then continues.
            openDesktop(index, data.name)
        }
        else if (data.online) {
            if (!data.serverSupported) {
                messageDialog.titleText = qsTr("Can't connect to %1").arg(data.name)
                messageDialog.text = qsTr("The server software on %1 is not supported by this version of Porta.").arg(data.name)
                messageDialog.open()
            }
            else if (data.paired) {
                openDesktop(index, data.name)
            }
            else {
                openPairing(index, data.name, data.uuid)
            }
        }
        else if (data.wakeable) {
            // Clicking an offline PC only wakes it; the user connects once it is online.
            computerModel.wakeComputer(index)
        }
        else {
            openFailure(index, data.name, false)
        }
    }

    function openMenu(index, data, anchor, atPointer) {
        startupHandled = true
        pcMenu.pcData = data
        if (atPointer) {
            pcMenu.popup()
        }
        else {
            pcMenu.popup(anchor, anchor.width - pcMenu.width, anchor.height + 4)
        }
    }

    function openApplications(showHidden) {
        if (pcMenu.currentComputerIndex() < 0) return
        stackView.push("qrc:/gui/AppView.qml", {
            "computerIndex": pcMenu.currentComputerIndex(),
            "objectName": qsTr("Applications on %1").arg(pcMenu.pcData.name),
            "computerName": pcMenu.pcData.name,
            "showHiddenGames": showHidden
        })
    }

    function openRename(index, name) {
        startupHandled = true
        var data = dataAt(index)
        if (!data) return
        renameDialog.pcUuid = data.uuid
        renameDialog.originalName = name
        renameDialog.open()
    }

    function openRemove(index, name, uuid) {
        startupHandled = true
        removeDialog.pcName = name
        removeDialog.pcUuid = uuid
        removeDialog.open()
    }

    // After "Agregar por nombre o IP": an unpaired new PC goes to the PIN page.
    function pairNewHost(uuid) {
        startupHandled = true
        newHostTimer.uuid = uuid
        newHostTimer.ticks = 0
        newHostTimer.restart()
    }
    Timer {
        id: newHostTimer
        property string uuid
        property int ticks: 0
        interval: 100
        repeat: true
        onTriggered: {
            ticks++
            var index = computerModel.indexOfUuid(uuid)
            var data = index >= 0 ? pcView.dataAt(index) : null
            if (data && !data.statusUnknown) {
                stop()
                if (data.online && !data.paired && stackView.currentItem === pcView) {
                    pcView.openPairing(index, data.name, data.uuid)
                }
            }
            else if (ticks > 50) {
                stop()
            }
        }
    }

    // ---- Opt-in "connect on startup" ------------------------------------

    // When Settings › Al abrir Porta names a computer, connect to it once
    // after launch if it is online and paired. Otherwise the list stays.
    Timer {
        id: startupTimer
        interval: 250
        repeat: true
        property int ticks: 0
        onTriggered: {
            if (pcView.startupHandled || !isGuiLaunch || StreamingPreferences.startupHost === "" ||
                    stackView.currentItem !== pcView) {
                pcView.startupHandled = true
                stop()
                return
            }
            ticks++
            var index = computerModel.indexOfUuid(StreamingPreferences.startupHost)
            var data = index >= 0 ? pcView.dataAt(index) : null
            if (data && data.online && data.paired && data.serverSupported) {
                pcView.startupHandled = true
                stop()
                openDesktop(index, data.name)
            }
            else if ((data && !data.statusUnknown && !data.online) || ticks > 40) {
                // Offline, unreachable, unknown host or still unknown after 10 s: show the list.
                pcView.startupHandled = true
                stop()
            }
        }
    }

    property var deviceRows: []
    property bool preselected: false
    function openingRect(target) { return surface.openingRect(target) }
    function refreshDevices() {
        var rows=[]
        var latest=0, latestKey=""
        for (var i=0;i<modelMirror.count;i++) {
            var d=dataAt(i)
            if(!d) continue
            var live=window.hostController.incoming && d.name===window.hostController.controllerName
            var mode=live ? "live" : d.waking ? "waking" : !d.online && !d.statusUnknown ? "off" : !d.paired && !d.statusUnknown ? "dashed" : "open"
            var status=live ? qsTr("Is controlling this computer") : d.waking ? qsTr("Waking up…") : d.statusUnknown ? qsTr("Checking…") : mode==="off" ? qsTr("Off") : mode==="dashed" ? qsTr("Not paired") : d.route===1 ? qsTr("Online · Same network") : qsTr("Online · Remote")
            rows.push({key:d.uuid,index:i,name:d.name,mode:mode,smallMode:mode==="open" || mode==="waking"?"lit":mode,status:status,
                       action:live ? qsTr("Disconnect") : d.waking ? "" : mode==="off" ? qsTr("Turn on") : mode==="dashed" ? qsTr("Pair") : qsTr("Connect"),
                       actionKind:live?"live":mode==="open"?"go":"solid",lastUsedText:d.lastUsed>0?Porta.lastUsedText(d.lastUsed):""})
            if(d.lastUsed>=latest) { latest=d.lastUsed; latestKey=d.uuid }
        }
        for(var j=0;j<phoneMirror.count;j++) {
            var ph=phoneMirror.itemAt(j)
            if(!ph) continue
            var opened=PhoneManager.activeSerial===ph.serial
            var pm=ph.state==="unauthorized"?"wait":ph.state!=="device" || (PhoneManager.lastError!=="" && (PhoneManager.errorSerial==="" || PhoneManager.errorSerial===ph.serial))?"attn":"open"
            rows.push({key:"phone:"+ph.serial,serial:ph.serial,phone:true,name:ph.name,mode:pm,smallMode:pm==="open" || pm==="wait"?"lit":pm,
                       status:opened?qsTr("Open in its own window"):pm==="wait"?qsTr("Accept the prompt on the phone"):pm==="attn"?qsTr("Permission needed"):ph.transport==="wireless"?qsTr("Ready · Wi-Fi"):qsTr("Ready · Cable"),
                       action:opened?qsTr("Close"):pm==="wait"?"":pm==="attn"?qsTr("See how"):qsTr("Connect"),actionKind:opened||pm!=="open"?"solid":"go",opened:opened,error:ph.state==="missing"?qsTr("This phone is no longer connected. Reconnect it or enable Wireless debugging."):PhoneManager.errorSerial===ph.serial?PhoneManager.lastError:""})
        }
        if(JSON.stringify(rows)!==JSON.stringify(deviceRows)) deviceRows=rows
        if(!preselected && latestKey!=="") { surface.selectedKey=latestKey; preselected=true }
    }
    Timer { interval: 250; repeat: true; running: true; triggeredOnStart: true; onTriggered: pcView.refreshDevices() }
    HomeSurface {
        id: surface; anchors.fill: parent
        devices: pcView.deviceRows
        blocked: window.hostController.incoming
        controllerName: window.hostController.controllerName
        onSelectedDevice: pcView.startupHandled=true
        onAddRequested: window.openAddDialog()
        onAction: function(d) {
            pcView.startupHandled=true
            if(d.mode==="live") window.hostController.disconnectClient()
            else if(d.phone) {
                if(d.opened) PhoneManager.close()
                else if(d.mode==="attn") PhoneManager.check(d.serial)
                else if(d.mode==="open" && !window.hostController.incoming) {
                    window.portalOrigin=surface.openingRect(window.contentItem)
                    stackView.push("qrc:/gui/PhoneSegue.qml",{serial:d.serial,computerName:d.name},StackView.Immediate)
                }
            }
            else pcView.primaryAction(d.index,pcView.dataAt(d.index))
        }
        onMenuRequested: function(d,anchor,atPointer) { if(!d.phone) pcView.openMenu(d.index,pcView.dataAt(d.index),anchor,atPointer) }
    }
    Repeater {
        id: phoneMirror; model: PhoneManager
        delegate: Item {
            required property string serial
            required property string name
            required property string state
            required property string transport
        }
    }

    // A delegate-independent mirror of the model: row data for actions and
    // the startup setting, and the first-run state.
    Repeater {
        id: modelMirror
        model: computerModel
        delegate: Item {
            required property string name
            required property bool online
            required property bool paired
            required property bool statusUnknown
            required property bool wakeable
            required property bool serverSupported
            required property string uuid
            required property bool waking
            required property int route
            required property double lastUsed
            required property var detailsMap

            function snapshot() {
                return {
                    "name": name, "online": online, "paired": paired, "statusUnknown": statusUnknown,
                    "wakeable": wakeable, "serverSupported": serverSupported, "uuid": uuid,
                    "waking": waking, "detailsMap": detailsMap, "route": route, "lastUsed": lastUsed
                }
            }

            onPairedChanged: recountTimer.restart()
            Component.onCompleted: recountTimer.restart()
            Component.onDestruction: recountTimer.restart()
        }
    }

    // Paired computers for Settings › When Porta opens.
    function pairedComputers() {
        var list = []
        for (var i = 0; i < modelMirror.count; i++) {
            var item = modelMirror.itemAt(i)
            if (item && item.paired) {
                list.push({ "name": item.name, "uuid": item.uuid })
            }
        }
        return list
    }

    function dataAt(index) {
        var item = modelMirror.itemAt(index)
        return item ? item.snapshot() : null
    }

    Timer {
        id: recountTimer
        interval: 0
        onTriggered: {
            var paired = false
            for (var i = 0; i < modelMirror.count; i++) {
                var item = modelMirror.itemAt(i)
                if (item && item.paired) {
                    paired = true
                    break
                }
            }
            pcView.hasPairedComputer = paired
            if (paired && !StreamingPreferences.hasPaired) {
                StreamingPreferences.hasPaired = true
                StreamingPreferences.save()
            }
        }
    }

    function testNetwork() {
        if (networkDialog.testing) return
        networkDialog.testing = true
        networkDialog.resultText = qsTr("Porta is testing whether this network blocks required ports…")
        networkDialog.open()
        computerModel.testConnectionForComputer(computerModel.indexOfUuid(pcMenu.pcData.uuid))
    }
    Connections {
        target: pcView.computerModel
        function onConnectionTestCompleted(result, blockedPorts) {
            networkDialog.testing = false
            networkDialog.resultText = result === -1
                ? qsTr("The network test server could not be reached. Check your Internet connection and try again.")
                : result === 0 ? qsTr("This network does not appear to be blocking Porta. If you still cannot connect, check the remote computer's firewall.")
                : qsTr("This network appears to be blocking Porta. Blocked ports:") + "\n" + blockedPorts
        }
    }
    PortaDialog {
        id: networkDialog
        objectName: "networkTestDialog"
        property bool testing: false
        property string resultText
        titleText: qsTr("Test Network")
        ColumnLayout {
            width: networkDialog.availableWidth
            PortaSpinner { Layout.alignment: Qt.AlignHCenter; visible: networkDialog.testing; size: 24 }
            PText { objectName: "networkTestResult"; Layout.fillWidth: true; text: networkDialog.resultText; wrapMode: Text.Wrap }
        }
        actions: [PortaButton { text: qsTr("Close"); kind: "text"; onClicked: networkDialog.close() }]
    }

    // ---- Menu and dialogs -------------------------------------------------

    NavigableMenu {
        id: pcMenu
        function currentComputerIndex() { return pcView.computerModel.indexOfUuid(pcData.uuid || "") }
        property var pcData: ({})
        initiator: surface

        NavigableMenuItem {
            text: qsTr("Applications")
            visible: !!pcMenu.pcData.online && !!pcMenu.pcData.paired
            onTriggered: pcView.openApplications(false)
        }
        NavigableMenuItem {
            text: qsTr("Show hidden applications")
            visible: !!pcMenu.pcData.online && !!pcMenu.pcData.paired
            onTriggered: pcView.openApplications(true)
        }
        NavigableMenuItem {
            text: qsTr("Turn on")
            visible: !pcMenu.pcData.online && !!pcMenu.pcData.wakeable
            onTriggered: { var index = pcMenu.currentComputerIndex(); if (index >= 0) computerModel.wakeComputer(index) }
        }
        NavigableMenuItem {
            text: pcMenu.pcData.paired ? qsTr("Pair again") : qsTr("Pair")
            visible: !!pcMenu.pcData.online
            onTriggered: pcView.openPairing(pcMenu.currentComputerIndex(), pcMenu.pcData.name, pcMenu.pcData.uuid)
        }
        NavigableMenuItem {
            text: qsTr("Enter a code")
            visible: !!pcMenu.pcData.online && !pcMenu.pcData.paired
            onTriggered: stackView.push("qrc:/gui/PairingView.qml", {computerIndex:pcMenu.currentComputerIndex(),computerName:pcMenu.pcData.name,computerUuid:pcMenu.pcData.uuid,computerModel:pcView.computerModel,enterCode:true})
        }
        NavigableMenuItem {
            text: qsTr("Rename")
            onTriggered: pcView.openRename(pcMenu.currentComputerIndex(), pcMenu.pcData.name)
        }
        NavigableMenuItem {
            text: qsTr("Details")
            onTriggered: {
                detailsDialog.pcName = pcMenu.pcData.name
                detailsDialog.details = pcMenu.pcData.detailsMap
                detailsDialog.open()
            }
        }
        NavigableMenuItem {
            objectName: "testNetwork"
            text: qsTr("Test Network")
            onTriggered: pcView.testNetwork()
        }
        PortaMenuSeparator {}
        NavigableMenuItem {
            text: qsTr("Remove")
            destructive: true
            onTriggered: pcView.openRemove(pcMenu.currentComputerIndex(), pcMenu.pcData.name, pcMenu.pcData.uuid)
        }
    }


    PortaDialog {
        id: renameDialog
        property string pcUuid
        property string originalName
        titleText: qsTr("Rename")

        onOpened: {
            nameField.text = originalName
            nameField.forceInputFocus()
            nameField.selectAll()
        }

        PortaTextField {
            id: nameField
            width: renameDialog.availableWidth
            label: qsTr("Name")
            onAccepted: if (text.trim() !== "") renameDialog.accept()
            Keys.onDownPressed: renameDialog.focusAction(0)
        }

        actions: [
            PortaButton { kind: "text"; text: qsTr("Cancel"); onClicked: renameDialog.reject() },
            PortaButton {
                kind: "filled"
                text: qsTr("Save")
                enabled: nameField.text.trim() !== ""
                onClicked: renameDialog.accept()
            }
        ]

        onAccepted: { var index = computerModel.indexOfUuid(pcUuid); if (index >= 0) computerModel.renameComputer(index, nameField.text.trim()) }
    }

    PortaDialog {
        id: removeDialog
        property string pcName
        property string pcUuid
        dialogWidth: 360
        titleText: qsTr("Remove %1?").arg(pcName)
        // Destructive: only Esc or Cancel dismiss.
        closePolicy: Popup.CloseOnEscape

        actions: [
            PortaButton { kind: "text"; text: qsTr("Cancel"); onClicked: removeDialog.reject() },
            PortaButton { kind: "textError"; text: qsTr("Remove"); onClicked: removeDialog.accept() }
        ]

        onAccepted: {
            if (StreamingPreferences.startupHost === pcUuid) {
                StreamingPreferences.startupHost = ""
                StreamingPreferences.save()
            }
            var index = computerModel.indexOfUuid(pcUuid)
            if (index >= 0) computerModel.deleteComputer(index)
        }
    }

    PortaDialog {
        id: detailsDialog
        property string pcName
        property var details: ({})
        titleText: pcName

        GridLayout {
            width: detailsDialog.availableWidth
            columns: 2
            columnSpacing: 24
            rowSpacing: 10

            Repeater {
                model: [
                    [qsTr("Status"), detailsDialog.details.online
                        ? qsTr("Online") + (Porta.routeText(detailsDialog.details.route) ? " · " + Porta.routeText(detailsDialog.details.route) : "")
                        : qsTr("Offline")],
                    [qsTr("Local address"), detailsDialog.details.localAddress || "—"],
                    [qsTr("Remote address"), detailsDialog.details.remoteAddress || "—"],
                    ["MAC", detailsDialog.details.mac || "—"],
                    [qsTr("Paired"), detailsDialog.details.paired ? qsTr("Yes") : qsTr("No")],
                    [qsTr("Server"), detailsDialog.details.server || "—"]
                ]
                delegate: Item {
                    required property var modelData
                    required property int index
                    Layout.columnSpan: 2
                    Layout.fillWidth: true
                    implicitHeight: Math.max(keyText.implicitHeight, valueText.implicitHeight)

                    PText {
                        id: keyText
                        anchors.left: parent.left
                        text: modelData[0]
                        color: Porta.surfaceTextVariant
                    }
                    TextEdit {
                        id: valueText
                        anchors.right: parent.right
                        anchors.left: keyText.right
                        anchors.leftMargin: 24
                        horizontalAlignment: Text.AlignRight
                        text: modelData[1]
                        readOnly: true
                        selectByMouse: true
                        wrapMode: Text.WrapAnywhere
                        color: Porta.surfaceText
                        selectionColor: Porta.alpha(Porta.primary, 0.35)
                        font.family: Porta.fontFamily
                        font.pixelSize: 14
                        font.features: { "tnum": 1 }
                    }
                }
            }
        }

        actions: [
            PortaButton { kind: "text"; text: qsTr("Close"); onClicked: detailsDialog.close() }
        ]
    }

    PortaDialog {
        id: messageDialog
        property string text
        PText {
            width: messageDialog.availableWidth
            text: messageDialog.text
            color: Porta.surfaceTextVariant
            wrapMode: Text.Wrap
        }
        actions: [
            PortaButton { kind: "text"; text: qsTr("Close"); onClicked: messageDialog.close() }
        ]
    }
}
