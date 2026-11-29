import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import ComputerModel 1.0
import ComputerManager 1.0
import StreamingPreferences 1.0
import SystemProperties 1.0
import SdlGamepadKeyNavigation 1.0
import PortaTheme 1.0

// Home: the list of computers. Clicking an online paired computer opens its
// desktop; that is the only path (besides the opt-in startup setting) that
// starts a stream.
FocusScope {
    id: pcView

    property ComputerModel computerModel: createModel()
    readonly property bool scrolled: list.contentY > list.originY + 1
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
        if (list.currentIndex === -1 && SdlGamepadKeyNavigation.getConnectedGamepads() > 0) {
            list.currentIndex = 0
        }
        list.forceActiveFocus()
        startupTimer.restart()
    }

    StackView.onDeactivating: {
        startupTimer.stop()
    }

    // ---- Actions -------------------------------------------------------

    function openDesktop(index, name) {
        startupHandled = true
        var component = Qt.createComponent("DesktopSegue.qml")
        var segue = component.createObject(stackView, {
            "computerIndex": index, "computerName": name, "computerModel": computerModel
        })
        stackView.push(segue)
    }

    function openPairing(index, name, uuid) {
        startupHandled = true
        var component = Qt.createComponent("PairingView.qml")
        var page = component.createObject(stackView, {
            "computerIndex": index, "computerName": name, "computerUuid": uuid, "computerModel": computerModel
        })
        stackView.push(page)
    }

    function openFailure(index, name, wakeable) {
        startupHandled = true
        var component = Qt.createComponent("DesktopSegue.qml")
        var segue = component.createObject(stackView, {
            "computerIndex": index, "computerName": name, "computerModel": computerModel,
            "initialFailure": "noResponse"
        })
        stackView.push(segue)
    }

    function primaryAction(index, data) {
        startupHandled = true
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
        pcMenu.pcIndex = index
        pcMenu.pcData = data
        if (atPointer) {
            pcMenu.popup()
        }
        else {
            pcMenu.popup(anchor, anchor.width - pcMenu.width, anchor.height + 4)
        }
    }

    function openApplications(showHidden) {
        var component = Qt.createComponent("AppView.qml")
        stackView.push(component.createObject(stackView, {
            "computerIndex": pcMenu.pcIndex,
            "objectName": qsTr("Applications on %1").arg(pcMenu.pcData.name),
            "computerName": pcMenu.pcData.name,
            "showHiddenGames": showHidden
        }))
    }

    function openRename(index, name) {
        startupHandled = true
        renameDialog.pcIndex = index
        renameDialog.originalName = name
        renameDialog.open()
    }

    function openRemove(index, name, uuid) {
        startupHandled = true
        removeDialog.pcIndex = index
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

    // ---- List ------------------------------------------------------------

    readonly property int gutter: Porta.gutter(width)
    readonly property int columnWidth: Math.min(Porta.contentMaxWidth, width - 2 * gutter)
    readonly property int columnX: Math.round((width - columnWidth) / 2)

    ListView {
        id: list
        anchors.fill: parent
        model: computerModel
        spacing: 2
        focus: true
        currentIndex: -1
        keyNavigationEnabled: true
        activeFocusOnTab: true
        boundsBehavior: Flickable.StopAtBounds
        topMargin: pcView.firstRun ? 0 : 8
        bottomMargin: 32
        visible: count > 0 || pcView.firstRun

        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        header: Loader {
            width: list.width
            active: pcView.firstRun
            visible: active
            height: active ? implicitHeight : 0
            sourceComponent: Item {
                implicitHeight: heroColumn.implicitHeight + 8

                ColumnLayout {
                    id: heroColumn
                    x: pcView.columnX
                    width: pcView.columnWidth
                    spacing: 0

                    Item {
                        Layout.alignment: Qt.AlignHCenter
                        Layout.preferredWidth: 264
                        Layout.preferredHeight: 144
                        Layout.topMargin: 0

                        PortaHalo {
                            width: 264
                            height: 264
                            anchors.centerIn: parent
                            middleStop: 0.5
                        }
                        Image {
                            anchors.centerIn: parent
                            width: 96
                            height: 96
                            source: Porta.dark ? "qrc:/res/porta/logo_dark.png" : "qrc:/res/porta/logo_light.png"
                            sourceSize.width: 256
                            sourceSize.height: 256
                            mipmap: true
                            smooth: true
                        }
                    }

                    PortaWordmark {
                        Layout.alignment: Qt.AlignHCenter
                        Layout.topMargin: 4
                        Layout.preferredWidth: 116
                        Layout.preferredHeight: 42
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.topMargin: 40
                        Layout.preferredHeight: 56
                        spacing: 16

                        PText {
                            Layout.fillWidth: true
                            text: qsTr("Pair a computer")
                            size: 22
                            lineHeightPx: 28
                            weight: 500
                            Accessible.role: Accessible.Heading
                        }
                        PortaSpinner {
                            size: 24
                            visible: StreamingPreferences.enableMdns
                        }
                    }
                }
            }
        }

        delegate: FocusScope {
            id: wrapper
            required property int index
            required property string name
            required property bool online
            required property bool paired
            required property bool statusUnknown
            required property bool wakeable
            required property bool serverSupported
            required property string uuid
            required property int route
            required property double lastUsed
            required property bool waking

            function snapshot() {
                return pcView.dataAt(index)
            }

            width: list.width
            height: pcRow.height

            PcRow {
                id: pcRow
                x: pcView.columnX
                width: pcView.columnWidth
                focus: true

                name: wrapper.name
                online: wrapper.online
                paired: wrapper.paired
                statusUnknown: wrapper.statusUnknown
                waking: wrapper.waking
                wakeable: wrapper.wakeable
                route: wrapper.route
                lastUsed: wrapper.lastUsed
                firstRun: pcView.firstRun
                firstInGroup: wrapper.index === 0
                lastInGroup: wrapper.index === list.count - 1
                wideEnough: pcView.width >= 560

                onPrimaryAction: pcView.primaryAction(wrapper.index, wrapper.snapshot())
                onPairRequested: pcView.openPairing(wrapper.index, wrapper.name, wrapper.uuid)
                onWakeRequested: { pcView.startupHandled = true; computerModel.wakeComputer(wrapper.index) }
                onMenuRequested: (anchor, atPointer) => pcView.openMenu(wrapper.index, wrapper.snapshot(), anchor, atPointer)
                onRenameRequested: pcView.openRename(wrapper.index, wrapper.name)
                onRemoveRequested: pcView.openRemove(wrapper.index, wrapper.name, wrapper.uuid)
                onActiveFocusChanged: if (activeFocus) list.currentIndex = wrapper.index
            }
        }

        footer: Item {
            width: list.width
            height: addRow.height + 16

            AddRow {
                id: addRow
                x: pcView.columnX
                y: list.count > 0 ? 16 : 8
                width: pcView.columnWidth
                onClicked: window.openAddDialog()
            }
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
            required property var detailsMap

            function snapshot() {
                return {
                    "name": name, "online": online, "paired": paired, "statusUnknown": statusUnknown,
                    "wakeable": wakeable, "serverSupported": serverSupported, "uuid": uuid,
                    "waking": waking, "detailsMap": detailsMap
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

    // Empty state: paired before, list now empty.
    ColumnLayout {
        anchors.centerIn: parent
        anchors.verticalCenterOffset: -32
        visible: list.count === 0 && !pcView.firstRun
        spacing: 0

        Rectangle {
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: 64
            Layout.preferredHeight: 88
            color: Porta.surfaceContainerHigh
            border.width: 1.5
            border.color: Porta.outlineVariant
            topLeftRadius: 32
            topRightRadius: 32
        }
        PText {
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: 24
            text: qsTr("No computers yet")
            size: 22
            lineHeightPx: 28
            weight: 500
            horizontalAlignment: Text.AlignHCenter
        }
        PortaButton {
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: 24
            kind: "container"
            elevated: true
            iconName: "add"
            text: qsTr("Add")
            onClicked: window.openAddDialog()
        }
    }

    // ---- Menu and dialogs -------------------------------------------------

    NavigableMenu {
        id: pcMenu
        property int pcIndex: -1
        property var pcData: ({})
        initiator: list.currentItem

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
            onTriggered: computerModel.wakeComputer(pcMenu.pcIndex)
        }
        NavigableMenuItem {
            text: pcMenu.pcData.paired ? qsTr("Pair again") : qsTr("Pair")
            visible: !!pcMenu.pcData.online
            onTriggered: pcView.openPairing(pcMenu.pcIndex, pcMenu.pcData.name, pcMenu.pcData.uuid)
        }
        NavigableMenuItem {
            text: qsTr("Rename")
            onTriggered: pcView.openRename(pcMenu.pcIndex, pcMenu.pcData.name)
        }
        NavigableMenuItem {
            text: qsTr("Details")
            onTriggered: {
                detailsDialog.pcName = pcMenu.pcData.name
                detailsDialog.details = pcMenu.pcData.detailsMap
                detailsDialog.open()
            }
        }
        PortaMenuSeparator {}
        NavigableMenuItem {
            text: qsTr("Remove")
            destructive: true
            onTriggered: pcView.openRemove(pcMenu.pcIndex, pcMenu.pcData.name, pcMenu.pcData.uuid)
        }
    }


    PortaDialog {
        id: renameDialog
        property int pcIndex: -1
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

        onAccepted: computerModel.renameComputer(pcIndex, nameField.text.trim())
    }

    PortaDialog {
        id: removeDialog
        property int pcIndex: -1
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
            computerModel.deleteComputer(pcIndex)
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
