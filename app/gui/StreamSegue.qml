import QtQuick
import QtQuick.Controls
import QtQuick.Window

import ComputerModel 1.0
import SdlGamepadKeyNavigation 1.0
import Session 1.0
import SystemProperties 1.0
import PortaTheme 1.0

// Runs a streaming session behind the "Conectando" portal page. Cancel
// interrupts the attempt; failures replace the page content in place.
PortalPage {
    id: segue

    property Session session
    property string appName
    property string computerName: appName
    property int computerIndex: -1
    property ComputerModel computerModel: null
    property string computerUuid: ""

    Component.onCompleted: {
        var data = rowData()
        if (computerUuid === "" && data) computerUuid = data.uuid
    }

    function currentComputerIndex() {
        return computerModel && computerUuid !== "" ? computerModel.indexOfUuid(computerUuid) : computerIndex
    }
    // Returns a new page that retries this launch (null hides Retry).
    property var retryFactory: null
    property bool isResume : false
    property bool quitAfter : false

    // Upstream stage text is kept for the log and the accessible description.
    property string stageText: ""
    property bool cancelling: false
    property bool quitAfterCancel: false
    property bool sessionRunning: false
    property bool streamStarted: false
    property var failureKind: 0
    property string failureDetail: ""
    property string launchErrorText: ""
    property bool showingFailure: false
    property string warningText: ""

    readonly property bool hideHeader: true
    objectName: computerName

    Accessible.description: stageText

    lit: !showingFailure
    title: showingFailure ? Porta.failureText(failureKind, computerName, failureDetail).title : computerName
    detail: showingFailure ? Porta.failureText(failureKind, computerName, failureDetail).detail : warningText
    status: showingFailure ? "" : (cancelling ? qsTr("Cancelling…") : qsTr("Connecting"))
    primaryText: {
        if (!showingFailure) return ""
        if (failureKind === Session.FK_REVOKED) return computerModel ? qsTr("Pair again") : ""
        if (failureKind === Session.FK_NO_RESPONSE && rowWakeable()) return qsTr("Turn on")
        return retryFactory ? qsTr("Retry") : ""
    }
    secondaryText: showingFailure ? qsTr("Back") : (cancelling ? "" : qsTr("Cancel"))

    function rowData() {
        var home = window.homeView()
        var index = currentComputerIndex()
        return home && home.dataAt && index >= 0 ? home.dataAt(index) : null
    }
    function rowWakeable() {
        var data = rowData()
        return !!(computerModel && data && data.wakeable)
    }

    onPrimaryClicked: {
        var index = currentComputerIndex()
        if (index < 0) { leaveAfterFailure(); return }
        if (failureKind === Session.FK_REVOKED) {
            var data = rowData()
            var pairing = Qt.createComponent("PairingView.qml")
            stackView.replace(segue, pairing.createObject(stackView, {
                "computerIndex": index, "computerName": computerName,
                "computerUuid": data ? data.uuid : "", "computerModel": computerModel
            }))
        }
        else if (failureKind === Session.FK_NO_RESPONSE && rowWakeable()) {
            computerModel.wakeComputer(index)
            stackView.pop()
        }
        else if (retryFactory) {
            stackView.replace(segue, retryFactory(index), StackView.Immediate)
        }
    }
    onSecondaryClicked: {
        if (showingFailure) {
            leaveAfterFailure()
        }
        else {
            cancel()
        }
    }

    function handleBack() {
        if (showingFailure) leaveAfterFailure()
        else cancel()
    }

    function leaveAfterFailure() {
        if (quitAfter) {
            Qt.quit()
        }
        else {
            stackView.pop()
        }
    }

    function cancel() {
        if (cancelling || showingFailure) {
            return
        }
        cancelling = true
        startSessionTimer.stop()
        if (sessionRunning) {
            // Interrupts the attempt; sessionFinished() follows.
            session.interrupt()
        }
        else {
            if (session) session.discard()
            finishCancel()
        }
    }

    function finishCancel() {
        SdlGamepadKeyNavigation.enable()
        window.visible = true
        if (quitAfterCancel || quitAfter) {
            Qt.quit()
        }
        else {
            stackView.pop()
        }
    }

    // Closing the window while connecting cancels first, then quits.
    function cancelAndQuit() {
        if (showingFailure) {
            return false
        }
        quitAfterCancel = true
        cancel()
        return true
    }

    function stageStarting(stage)
    {
        stageText = qsTr("Starting %1...").arg(stage)
    }

    function stageFailed(stage, errorCode, failingPorts)
    {
        launchErrorText = qsTr("Starting %1 failed: Error %2").arg(stage).arg(errorCode)
    }

    function launchFailure(kind, detail)
    {
        // Keep the first, most specific cause.
        if (failureKind === 0 || failureKind === Session.FK_OTHER) {
            failureKind = kind
            failureDetail = detail
        }
    }

    function connectionStarted()
    {
        if (cancelling) {
            // The connection came up after Cancel; tear it down.
            session.interrupt()
            return
        }
        streamStarted = true

        // Hide the window now that streaming has begun
        window.visible = false
    }

    function displayLaunchError(text)
    {
        launchErrorText = text
        console.error(text)
    }

    function quitStarting()
    {
        // Avoid the push transition animation
        var component = Qt.createComponent("QuitSegue.qml")
        stackView.replace(stackView.currentItem, component.createObject(stackView, {
            "appName": appName, "computerName": computerName
        }), StackView.Immediate)

        // Show the Qt window again to show quit segue
        window.visible = true
    }

    function sessionFinished(portTestResult)
    {
        sessionRunning = false

        // Re-enable GUI gamepad usage now
        SdlGamepadKeyNavigation.enable()

        if (cancelling) {
            finishCancel()
            return
        }

        var failed = launchErrorText !== "" || failureKind !== 0
        if (!failed) {
            // Normal end (including the host app quitting): back to the list.
            window.visible = true
            if (quitAfter) {
                Qt.quit()
            }
            else {
                stackView.pop()
            }
            return
        }

        if (failureKind === 0) {
            failureKind = Session.FK_OTHER
            failureDetail = launchErrorText
        }
        if (portTestResult !== 0 && portTestResult !== -1 && failureKind === Session.FK_OTHER) {
            failureDetail += (failureDetail ? "\n\n" : "") +
                    qsTr("This network seems to be blocking Porta. Streaming over the Internet may not work while connected to it.")
        }

        // Show the window again with the failure in place.
        window.visible = true
        showingFailure = true
        focusDefault()
    }

    function sessionReadyForDeletion()
    {
        // Garbage collect the Session object since it's pretty heavyweight
        // and keeps other libraries (like SDL_TTF) around until it is deleted.
        session = null
        gc()
    }

    StackView.onDeactivating: {
        // Re-enable GUI gamepad usage now
        SdlGamepadKeyNavigation.enable()
    }

    property bool activatedOnce: false
    StackView.onActivated: {
        focusDefault()
        if (activatedOnce) {
            return
        }
        activatedOnce = true

        if (!session) {
            // No session could be created (e.g. the app vanished).
            launchErrorText = qsTr("The app could not be started.")
            sessionFinished(0)
            return
        }

        // Hook up our signals
        session.stageStarting.connect(stageStarting)
        session.stageFailed.connect(stageFailed)
        session.launchFailure.connect(launchFailure)
        session.connectionStarted.connect(connectionStarted)
        session.displayLaunchError.connect(displayLaunchError)
        session.quitStarting.connect(quitStarting)
        session.sessionFinished.connect(sessionFinished)
        session.readyForDeletion.connect(sessionReadyForDeletion)

        // Ensure the SystemProperties async thread is finished,
        // since it may currently be using the SDL video subsystem
        SystemProperties.waitForAsyncLoad()

        // Kick off the stream
        streamLoader.active = true
    }

    Timer {
        id: startSessionTimer
        onTriggered: {
            if (segue.cancelling) {
                return
            }

            // Garbage collect QML stuff before we start streaming,
            // since we'll probably be streaming for a while and we
            // won't be able to GC during the stream.
            gc()

            // Run the streaming session to completion
            segue.sessionRunning = true
            session.start()
        }
    }

    Loader {
        id: streamLoader
        active: false
        asynchronous: true

        onLoaded: {
            if (segue.cancelling) {
                segue.finishCancel()
                return
            }

            // Stop GUI gamepad usage now
            SdlGamepadKeyNavigation.disable()

            // Initialize the session and probe for host/client capabilities
            if (!session.initialize(window)) {
                sessionFinished(0);
                sessionReadyForDeletion();
                return;
            }

            // Launch warnings show under the title for a moment before starting.
            startSessionTimer.interval = 0
            if (session.launchWarnings.length > 0) {
                for (var i = 0; i < session.launchWarnings.length; i++) {
                    console.warn(session.launchWarnings[i])
                }
                segue.warningText = session.launchWarnings.join("\n")
                startSessionTimer.interval = 3000
            }

            // Start the timer to wait for warnings (or start the session immediately)
            startSessionTimer.start()
        }

        sourceComponent: Item {}
    }
}
