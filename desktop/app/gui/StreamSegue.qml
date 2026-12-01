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
    // Returns properties for a new StreamSegue (null hides Retry).
    property var retryFactory: null
    property url retryUrl: ""
    property var retryProperties: ({})
    property bool abandoned: false
    property bool initialized: false
    property var sessionLease: null
    property bool isResume : false
    property bool quitAfter : false

    // Upstream stage text is kept for the log and the accessible description.
    property string stageText: ""
    property bool cancelling: false
    property bool quitAfterCancel: false
    property bool sessionRunning: false
    property bool sessionNeedsCleanup: false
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
        return retryFactory || retryUrl.toString() !== "" ? qsTr("Retry") : ""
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
            stackView.replace(segue, "qrc:/gui/PairingView.qml", {
                "computerIndex": index, "computerName": computerName,
                "computerUuid": data ? data.uuid : "", "computerModel": computerModel
            })
        }
        else if (retryUrl.toString() !== "") {
            stackView.replace(segue, retryUrl, Object.assign({}, retryProperties, {computerIndex: index}), StackView.Immediate)
        }
        else if (retryFactory) {
            var retry = retryFactory(index)
            stackView.replace(segue, "qrc:/gui/StreamSegue.qml", retry, StackView.Immediate)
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
            discardPendingSession()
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
            closeToHome(function(){stackView.pop(null,StackView.Immediate)})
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
        session.presentationDelay = Porta.reducedMotion ? 0 : 950 + (phase==="opening" ? Math.max(0,openingDuration-(Date.now()-openingStarted)) : 0)
        cross()
    }

    onCrossed: window.visible = false

    function displayLaunchError(text)
    {
        launchErrorText = text
        console.error(text)
    }

    function quitStarting()
    {
        if (abandoned) return
        // Streaming has ended. The replacement owns completion while the
        // window's SessionLease retains the session through deferred cleanup.
        sessionRunning = false
        // Avoid the push transition animation
        stackView.replace(segue, "qrc:/gui/QuitSegue.qml", {
            "appName": appName, "computerName": computerName,
            "closingSession": session, "quitAfter": quitAfter
        }, StackView.Immediate)

        // Show the Qt window again to show quit segue
        window.visible = true
    }

    function sessionFinished(portTestResult)
    {
        sessionRunning = false
        if (abandoned) return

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
        sessionNeedsCleanup = false
        // Garbage collect the Session object since it's pretty heavyweight
        // and keeps other libraries (like SDL_TTF) around until it is deleted.
        session = null
        gc()
    }

    Connections {
        target: segue.session
        function onInitializationFinished(success) { segue.initializationFinished(success) }
        function onStageStarting(stage) { segue.stageStarting(stage) }
        function onStageFailed(stage, code, ports) { segue.stageFailed(stage, code, ports) }
        function onLaunchFailure(kind, detail) { segue.launchFailure(kind, detail) }
        function onConnectionStarted() { segue.connectionStarted() }
        function onDisplayLaunchError(text) { segue.displayLaunchError(text) }
        function onQuitStarting() { segue.quitStarting() }
        function onSessionFinished(result) { segue.sessionFinished(result) }
        function onReadyForDeletion() { segue.sessionReadyForDeletion() }
    }

    function discardPendingSession() {
        if (session) session.discard()
        if (sessionLease) { sessionLease.release(); sessionLease = null }
    }
    function abandon() {
        if (abandoned) return
        abandoned = true
        startSessionTimer.stop()
        if (sessionNeedsCleanup) { if (sessionRunning && session) session.interrupt() }
        else discardPendingSession()
    }
    StackView.onRemoved: abandon()
    Component.onDestruction: abandon()

    StackView.onDeactivating: {
        startSessionTimer.stop()
        // Re-enable GUI gamepad usage now
        SdlGamepadKeyNavigation.enable()
    }

    property bool activatedOnce: false
    StackView.onActivated: {
        focusDefault()
        if (activatedOnce) {
            if (initialized && !streamStarted && !sessionRunning && !cancelling && !showingFailure) startSessionTimer.start()
            return
        }
        activatedOnce = true

        if (!session) {
            // No session could be created (e.g. the app vanished).
            launchErrorText = qsTr("The app could not be started.")
            sessionFinished(0)
            return
        }

        // Keep the Session alive if this page is removed during worker cleanup.
        sessionLease = window.holdSession(session)

        // Ensure the SystemProperties async thread is finished,
        // since it may currently be using the SDL video subsystem
        SystemProperties.waitForAsyncLoad()

        // Kick off the stream
        streamLoader.active = true
    }

    Timer {
        id: startSessionTimer
        onTriggered: {
            if (segue.cancelling || segue.abandoned || !segue.initialized || stackView.currentItem !== segue) {
                return
            }

            // Garbage collect QML stuff before we start streaming,
            // since we'll probably be streaming for a while and we
            // won't be able to GC during the stream.
            gc()

            // Run the streaming session to completion
            segue.sessionNeedsCleanup = true
            segue.sessionRunning = true
            session.presentationDelay = isGuiLaunch && !Porta.reducedMotion ? 950 : 0
            session.start()
        }
    }

    function initializationFinished(success) {
        if (abandoned || cancelling) return
        if (!success) {
            if (launchErrorText === "" && failureKind === 0) launchErrorText = qsTr("The app could not be started.")
            sessionFinished(0)
            discardPendingSession()
            sessionReadyForDeletion()
            return
        }
        initialized = true
        startSessionTimer.interval = 0
        if (session.launchWarnings.length > 0) {
            for (var i = 0; i < session.launchWarnings.length; i++) console.warn(session.launchWarnings[i])
            warningText = session.launchWarnings.join("\n")
            startSessionTimer.interval = 3000
        }
        if (stackView.currentItem === segue) startSessionTimer.start()
    }

    Loader {
        id: streamLoader
        active: false
        asynchronous: true

        onLoaded: {
            if (segue.cancelling || segue.abandoned) return

            // Stop GUI gamepad usage now
            SdlGamepadKeyNavigation.disable()

            // Admission can wait on the local host without blocking the GUI.
            session.initializeAsync(window)
        }

        sourceComponent: Item {}
    }
}
