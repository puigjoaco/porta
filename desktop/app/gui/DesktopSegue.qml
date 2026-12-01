import QtQuick
import QtQuick.Controls

import AppModel 1.0
import ComputerManager 1.0
import ComputerModel 1.0
import Session 1.0
import PortaTheme 1.0

// "Conectando": waits for the host's status and its Desktop app, then hands
// over to StreamSegue (same portal page). Errors are shown in place.
PortalPage {
    id: segue

    property string computerUuid: ""
    property int computerIndex
    property string computerName
    property ComputerModel computerModel
    // "" or "noResponse" to open directly on the failure page.
    property string initialFailure: ""

    property bool started: false
    property bool finished: false
    property var failureKind: 0
    property bool wakeable: false
    // Status from before this attempt may be stale; give polling a moment
    // before reporting the host as unreachable.
    property double attemptStart: 0

    readonly property bool hideHeader: true
    objectName: computerName

    lit: failureKind === 0
    title: failureKind === 0 ? computerName : Porta.failureText(failureKind, computerName, "").title
    detail: failureKind===0?"":Porta.failureText(failureKind,computerName,"").detail
    status: failureKind === 0 ? qsTr("Connecting") : ""
    primaryText: {
        if (failureKind === 0) return ""
        if (failureKind === Session.FK_NO_RESPONSE) return qsTr("Retry")
        if (failureKind === "desktopMissing") return qsTr("View applications")
        return qsTr("Retry")
    }
    secondaryText: failureKind === 0 ? qsTr("Cancel") : qsTr("Back")

    function currentComputerIndex() {
        return computerModel && computerUuid !== "" ? computerModel.indexOfUuid(computerUuid) : -1
    }

    function retryProperties() {
        return {computerIndex: currentComputerIndex(), computerUuid: computerUuid,
                computerName: computerName, computerModel: computerModel}
    }

    function rowData() {
        var home = window.homeView()
        return home && home.dataAt ? home.dataAt(currentComputerIndex()) : null
    }

    function showFailure(kind) {
        poll.stop()
        deadline.stop()
        var data = rowData()
        wakeable = !!(data && data.wakeable)
        failureKind = kind
        focusDefault()
    }

    function retry() {
        failureKind = 0
        finished = false
        attemptStart = Date.now()
        deadline.interval = 15000
        deadline.restart()
        poll.restart()
    }

    onPrimaryClicked: {
        if (failureKind === "desktopMissing") {
            if (currentComputerIndex() < 0) return
            stackView.replace(segue, "qrc:/gui/AppView.qml", {
                "computerIndex": currentComputerIndex(), "computerName": computerName,
                "objectName": qsTr("Applications on %1").arg(computerName), "showHiddenGames": true
            })
        }
        else {
            retry()
        }
    }
    onSecondaryClicked: leave()

    function leave() {
        finished = true
        poll.stop()
        deadline.stop()
        closeToHome(function(){stackView.pop(null,StackView.Immediate)})
    }
    function handleBack() { leave() }

    AppModel {
        id: apps
        objectName: "desktopApps"
        // Polling below handles offline and unpaired results in place.
    }

    Component.onCompleted: {
        if (computerUuid === "") {
            var home = window.homeView()
            var data = home && home.dataAt ? home.dataAt(computerIndex) : null
            if (data) computerUuid = data.uuid
        }
        var index = currentComputerIndex()
        if (index < 0) { showFailure(Session.FK_NO_RESPONSE); return }
        apps.initialize(ComputerManager, index, true)
        if (initialFailure === "noResponse") {
            showFailure(Session.FK_NO_RESPONSE)
        }
    }

    StackView.onActivated: {
        if (!finished && failureKind === 0) {
            if (!started) {
                started = true
                attemptStart = Date.now()
            }
            deadline.interval = Math.max(1, 15000 - (Date.now() - attemptStart))
            deadline.start()
            poll.start()
        }
        focusDefault()
    }
    StackView.onDeactivating: {
        poll.stop()
        deadline.stop()
    }

    // Host pairing state and the first app-list fetch can arrive on separate
    // polls. Wait for both instead of briefly showing anything else.
    Timer {
        id: poll
        objectName: "desktopPoll"
        interval: 200
        repeat: true
        triggeredOnStart: true
        onTriggered: {
            if (segue.finished) return
            var data = segue.rowData()
            if (!data || data.statusUnknown) return
            if (!data.online) {
                if (Date.now() - segue.attemptStart >= 3000) {
                    segue.showFailure(Session.FK_NO_RESPONSE)
                }
                return
            }
            if (!data.paired) {
                // Clicked while refreshing and the host turned out unpaired.
                segue.finished = true
                poll.stop()
                deadline.stop()
                stackView.replace(segue, "qrc:/gui/PairingView.qml", {
                    "computerIndex": currentComputerIndex(), "computerName": computerName,
                    "computerUuid": computerUuid, "computerModel": computerModel
                }, StackView.Immediate)
                return
            }

            var desktopId = apps.getDesktopAppId()
            if (desktopId === 0) return

            segue.finished = true
            poll.stop()
            deadline.stop()

            var runningId = apps.getRunningAppId()
            if (runningId !== 0 && runningId !== desktopId) {
                quitDialog.appName = apps.getRunningAppName()
                quitDialog.open()
                return
            }
            segue.startStream(runningId === desktopId)
        }
    }

    Timer {
        id: deadline
        objectName: "desktopDeadline"
        interval: 15000
        onTriggered: {
            var data = segue.rowData()
            if (data && data.online && data.paired) {
                segue.showFailure("desktopMissing")
            }
            else {
                segue.showFailure(Session.FK_NO_RESPONSE)
            }
        }
    }

    function startStream(isResume) {
        if (currentComputerIndex() < 0) { showFailure(Session.FK_NO_RESPONSE); return }
        stackView.replace(segue, "qrc:/gui/StreamSegue.qml", {
            "skipOpening": segue.phase !== "opening", "progress": segue.progress,
            "backdrop": segue.backdrop, "angle": segue.angle, "startRect": segue.startRect,
            "openingDuration": Math.max(0,segue.openingDuration-(Date.now()-segue.openingStarted)),
            "session": apps.createDesktopSession(), "appName": qsTr("Desktop"),
            "computerName": computerName, "computerIndex": currentComputerIndex(), "computerUuid": computerUuid,
            "computerModel": computerModel, "isResume": isResume,
            "retryUrl": "qrc:/gui/DesktopSegue.qml", "retryProperties": retryProperties()
        }, StackView.Immediate)
    }

    PortaDialog {
        id: quitDialog
        property string appName
        dialogWidth: 460
        titleText: qsTr("Close %1 on %2?").arg(appName).arg(segue.computerName)
        closePolicy: Popup.CloseOnEscape

        PText {
            width: quitDialog.availableWidth
            text: qsTr("To open the desktop it has to be closed. Anything unsaved will be lost.")
            color: Porta.surfaceTextVariant
            wrapMode: Text.Wrap
        }

        actions: [
            PortaButton { kind: "text"; text: qsTr("Cancel"); onClicked: quitDialog.reject() },
            PortaButton { kind: "destructive"; text: qsTr("Close and connect"); onClicked: quitDialog.accept() }
        ]

        onRejected: segue.leave()
        onAccepted: {
            if (currentComputerIndex() < 0) { showFailure(Session.FK_NO_RESPONSE); return }
            stackView.replace(segue, "qrc:/gui/QuitSegue.qml", {
                "appName": appName, "computerName": segue.computerName,
                "quitComputerModel": computerModel, "quitComputerUuid": computerUuid,
                "nextSession": apps.createDesktopSession(), "nextAppName": qsTr("Desktop"),
                "nextStreamProperties": {
                    "computerName": segue.computerName, "computerIndex": currentComputerIndex(),
                    "computerUuid": computerUuid, "computerModel": computerModel,
                    "retryUrl": "qrc:/gui/DesktopSegue.qml", "retryProperties": retryProperties()
                }
            }, StackView.Immediate)
        }
    }
}
