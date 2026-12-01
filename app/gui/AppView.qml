import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Effects

import AppModel 1.0
import ComputerManager 1.0
import SdlGamepadKeyNavigation 1.0
import PortaTheme 1.0

// "Aplicaciones de <equipo>": the host's apps as rows. Clicking an app
// launches it (same Conectando flow); ⋮ offers closing the running app.
FocusScope {
    id: appView

    property int computerIndex
    property string computerName
    property AppModel appModel: createModel()
    property bool showHiddenGames: false
    readonly property bool scrolled: list.contentY > list.originY + 1

    readonly property int gutter: Porta.gutter(width)
    readonly property int columnWidth: Math.min(Porta.contentMaxWidth, width - 2 * gutter)
    readonly property int columnX: Math.round((width - columnWidth) / 2)

    function computerLost()
    {
        // Go back to the PC view on PC loss
        stackView.pop()
    }

    function createModel()
    {
        var model = Qt.createQmlObject('import AppModel 1.0; AppModel {}', appView, '')
        model.initialize(ComputerManager, computerIndex, showHiddenGames)
        return model
    }

    StackView.onActivated: {
        appModel.computerLost.connect(computerLost)
        if (list.currentIndex === -1 && SdlGamepadKeyNavigation.getConnectedGamepads() > 0) {
            list.currentIndex = 0
        }
        list.forceActiveFocus()
    }

    StackView.onDeactivating: {
        appModel.computerLost.disconnect(computerLost)
    }

    function homeModel() {
        var home = window.homeView()
        return home ? home.computerModel : null
    }

    function launch(index, name, appid) {
        var runningId = appModel.getRunningAppId()
        if (runningId !== 0 && runningId !== appid) {
            quitDialog.runningName = appModel.getRunningAppName()
            quitDialog.nextName = name
            quitDialog.nextIndex = index
            quitDialog.open()
            return
        }
        stackView.push("qrc:/gui/StreamSegue.qml", createStreamSegue(index, name, runningId === appid))
    }

    function createStreamSegue(index, name, isResume, currentComputerIndex) {
        return {
            "appName": name,
            "session": appModel.createSessionForApp(index),
            "isResume": isResume,
            "computerName": computerName,
            "computerIndex": currentComputerIndex === undefined ? computerIndex : currentComputerIndex,
            "computerModel": homeModel(),
            "retryFactory": function(computerRow) { return appView.createStreamSegue(index, name, false, computerRow) }
        }
    }

    function closeRunning() {
        stackView.push("qrc:/gui/QuitSegue.qml", {
            "appName": appModel.getRunningAppName(), "computerName": computerName,
            "quitRunningAppFn": function() { appModel.quitRunningApp() }
        })
    }

    ListView {
        id: list
        anchors.fill: parent
        model: appModel
        spacing: 2
        topMargin: 8
        bottomMargin: 32
        focus: true
        currentIndex: -1
        keyNavigationEnabled: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar {}

        delegate: FocusScope {
            id: wrapper
            required property int index
            required property string name
            required property bool hidden
            required property bool directLaunch
            required property bool running
            required property string boxart
            required property int appid

            width: list.width
            height: row.height

            ItemDelegate {
                id: row
                x: appView.columnX
                width: appView.columnWidth
                implicitHeight: Math.max(72, labels.implicitHeight + 24)
                padding: 0
                verticalPadding: 0
                horizontalPadding: 0
                topInset: 0
                bottomInset: 0
                hoverEnabled: true
                focus: true
                Accessible.name: wrapper.running ? wrapper.name + ", " + qsTr("In use") : wrapper.name

                onClicked: appView.launch(wrapper.index, wrapper.name, wrapper.appid)
                Keys.onReturnPressed: clicked()
                Keys.onEnterPressed: clicked()
                Keys.onMenuPressed: openMenu(moreButton)
                onActiveFocusChanged: if (activeFocus) list.currentIndex = wrapper.index

                function openMenu(anchor) {
                    appMenu.appIndex = wrapper.index
                    appMenu.appName = wrapper.name
                    appMenu.appId = wrapper.appid
                    appMenu.appRunning = wrapper.running
                    appMenu.appHidden = wrapper.hidden
                    appMenu.appDirectLaunch = wrapper.directLaunch
                    appMenu.popup(anchor, anchor.width - appMenu.width, anchor.height + 4)
                }

                TapHandler {
                    acceptedButtons: Qt.RightButton
                    onTapped: row.openMenu(moreButton)
                }

                background: Item {
                    Rectangle {
                        id: fill
                        anchors.fill: parent
                        color: Porta.surfaceContainer
                        topLeftRadius: wrapper.index === 0 ? Porta.radiusGroup : Porta.radiusSmall
                        topRightRadius: topLeftRadius
                        bottomLeftRadius: wrapper.index === list.count - 1 ? Porta.radiusGroup : Porta.radiusSmall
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
                        radius: fill.topLeftRadius + 4
                    }
                }

                contentItem: RowLayout {
                    spacing: 16

                    Rectangle {
                        Layout.leftMargin: 16
                        Layout.preferredWidth: 44
                        Layout.preferredHeight: 44
                        radius: Porta.radiusTile
                        color: Porta.tertiaryContainer
                        clip: true

                        // Box art cropped to the tile when the host provides it.
                        Image {
                            id: art
                            anchors.fill: parent
                            source: wrapper.boxart
                            fillMode: Image.PreserveAspectCrop
                            sourceSize.width: 88
                            asynchronous: true
                            visible: false
                        }
                        // Placeholder art (GFE/Sunshine defaults) is ignored.
                        readonly property bool hasArt: art.status === Image.Ready &&
                            !((art.implicitWidth === 130 && art.implicitHeight === 180) ||
                              (art.implicitWidth === 628 && art.implicitHeight === 888) ||
                              (art.implicitWidth === 200 && art.implicitHeight === 266))

                        Rectangle {
                            id: artMask
                            anchors.fill: parent
                            radius: Porta.radiusTile
                            visible: false
                            layer.enabled: true
                        }
                        MultiEffect {
                            anchors.fill: parent
                            visible: parent.hasArt
                            source: art
                            maskEnabled: true
                            maskSource: artMask
                        }

                        PIcon {
                            anchors.centerIn: parent
                            visible: !parent.hasArt
                            glyph: wrapper.name.toLowerCase().indexOf("desktop") >= 0 ? "desktop" : "apps"
                            color: Porta.tertiaryContainerContent
                        }
                    }

                    ColumnLayout {
                        id: labels
                        Layout.fillWidth: true
                        spacing: 0

                        PText {
                            Layout.fillWidth: true
                            text: wrapper.name
                            size: 16
                            lineHeightPx: 24
                            weight: 500
                            wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                            maximumLineCount: 2
                            elide: Text.ElideRight
                        }
                        RowLayout {
                            visible: wrapper.running
                            spacing: 6
                            Rectangle {
                                width: 8
                                height: 8
                                radius: 4
                                color: Porta.online
                            }
                            PText {
                                text: qsTr("In use")
                                color: Porta.surfaceTextVariant
                            }
                        }
                    }

                    PortaIconButton {
                        id: moreButton
                        Layout.rightMargin: 8
                        iconName: "more"
                        tip: qsTr("More options")
                        focusPolicy: Qt.NoFocus
                        onClicked: row.openMenu(moreButton)
                    }
                }
            }
        }
    }

    PText {
        anchors.centerIn: parent
        width: appView.columnWidth
        visible: list.count === 0
        text: qsTr("No applications to show")
        color: Porta.surfaceTextVariant
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
    }

    NavigableMenu {
        id: appMenu
        objectName: "appMenu"
        property int appIndex: -1
        property string appName
        property int appId: 0
        property bool appRunning: false
        property bool appHidden: false
        property bool appDirectLaunch: false
        initiator: list.currentItem

        NavigableMenuItem {
            text: appMenu.appRunning ? qsTr("Resume") : qsTr("Open")
            onTriggered: appView.launch(appMenu.appIndex, appMenu.appName, appMenu.appId)
        }
        NavigableMenuItem {
            objectName: "toggleAppHidden"
            text: appMenu.appHidden ? qsTr("Unhide") : qsTr("Hide")
            enabled: appMenu.appHidden || (!appMenu.appRunning && !appMenu.appDirectLaunch)
            onTriggered: appModel.setAppHidden(appMenu.appIndex, !appMenu.appHidden)
        }
        NavigableMenuItem {
            text: qsTr("Close on %1").arg(appView.computerName)
            visible: appMenu.appRunning
            destructive: true
            onTriggered: closeDialog.open()
        }
    }

    PortaDialog {
        id: closeDialog
        dialogWidth: 400
        titleText: qsTr("Close %1 on %2?").arg(appModel.getRunningAppName()).arg(appView.computerName)
        closePolicy: Popup.CloseOnEscape

        PText {
            width: closeDialog.availableWidth
            text: qsTr("Anything unsaved will be lost.")
            color: Porta.surfaceTextVariant
            wrapMode: Text.Wrap
        }
        actions: [
            PortaButton { kind: "text"; text: qsTr("Cancel"); onClicked: closeDialog.reject() },
            PortaButton { kind: "destructive"; text: qsTr("Close"); onClicked: closeDialog.accept() }
        ]
        onAccepted: appView.closeRunning()
    }

    PortaDialog {
        id: quitDialog
        property string runningName
        property string nextName
        property int nextIndex: -1
        dialogWidth: 460
        titleText: qsTr("Close %1 on %2?").arg(runningName).arg(appView.computerName)
        closePolicy: Popup.CloseOnEscape

        PText {
            width: quitDialog.availableWidth
            text: qsTr("To open %1 it has to be closed. Anything unsaved will be lost.").arg(quitDialog.nextName)
            color: Porta.surfaceTextVariant
            wrapMode: Text.Wrap
        }
        actions: [
            PortaButton { kind: "text"; text: qsTr("Cancel"); onClicked: quitDialog.reject() },
            PortaButton { kind: "destructive"; text: qsTr("Close and connect"); onClicked: quitDialog.accept() }
        ]
        onAccepted: {
            var index = nextIndex
            var name = nextName
            stackView.push("qrc:/gui/QuitSegue.qml", {
                "appName": runningName, "computerName": appView.computerName,
                "quitRunningAppFn": function() { appModel.quitRunningApp() },
                "nextSession": appModel.createSessionForApp(index), "nextAppName": name,
                "nextStreamProperties": {
                    "computerName": appView.computerName, "computerIndex": appView.computerIndex,
                    "computerModel": appView.homeModel(),
                    "retryFactory": function() { return appView.createStreamSegue(index, name, false) }
                }
            })
        }
    }
}
