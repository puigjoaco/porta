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

    function rowData() {
        var home = window.homeView()
        return home && home.dataAt ? home.dataAt(computerIndex) : null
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
        deadline.restart()
        poll.restart()
    }

    onPrimaryClicked: {
        if (failureKind === "desktopMissing") {
            var component = Qt.createComponent("AppView.qml")
            stackView.replace(segue, component.createObject(stackView, {
                "computerIndex": computerIndex, "computerName": computerName,
                "objectName": qsTr("Applications on %1").arg(computerName), "showHiddenGames": true
            }))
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
        // Polling below handles offline and unpaired results in place.
    }

    Component.onCompleted: {
        apps.initialize(ComputerManager, computerIndex, true)
        if (initialFailure === "noResponse") {
            showFailure(Session.FK_NO_RESPONSE)
        }
    }

    StackView.onActivated: {
        if (!started && failureKind === 0) {
            started = true
            attemptStart = Date.now()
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
                var pairing = Qt.createComponent("PairingView.qml")
                stackView.replace(segue, pairing.createObject(stackView, {
                    "computerIndex": computerIndex, "computerName": computerName,
                    "computerUuid": data.uuid, "computerModel": computerModel
                }), StackView.Immediate)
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

    function retryFn(currentIndex) {
        var component = Qt.createComponent("DesktopSegue.qml")
        return component.createObject(stackView, {
            "computerIndex": currentIndex === undefined ? computerIndex : currentIndex,
            "computerName": computerName, "computerModel": computerModel
        })
    }

    function startStream(isResume) {
        var component = Qt.createComponent("StreamSegue.qml")
        stackView.replace(segue, component.createObject(stackView, {
            "skipOpening": segue.phase !== "opening", "progress": segue.progress,
            "backdrop": segue.backdrop, "angle": segue.angle, "startRect": segue.startRect,
            "openingDuration": Math.max(0,segue.openingDuration-(Date.now()-segue.openingStarted)),
            "session": apps.createDesktopSession(), "appName": qsTr("Desktop"),
            "computerName": computerName, "computerIndex": computerIndex,
            "computerModel": computerModel, "isResume": isResume,
            "retryFactory": segue.retryFn
        }), StackView.Immediate)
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
            var component = Qt.createComponent("QuitSegue.qml")
            stackView.replace(segue, component.createObject(stackView, {
                "appName": appName, "computerName": segue.computerName,
                "quitRunningAppFn": function() { apps.quitRunningApp() },
                "nextSession": apps.createDesktopSession(), "nextAppName": qsTr("Desktop"),
                "nextStreamProperties": {
                    "computerName": segue.computerName, "computerIndex": segue.computerIndex,
                    "computerModel": segue.computerModel, "retryFactory": segue.retryFn
                }
            }), StackView.Immediate)
        }
    }
}
