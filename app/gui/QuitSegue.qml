import QtQuick
import QtQuick.Controls

import ComputerManager 1.0
import ComputerModel 1.0
import Session 1.0
import SdlGamepadKeyNavigation 1.0
import PortaTheme 1.0

// "Cerrando <app>…" on the portal page; continues to the next stream if one
// was requested (e.g. "Cerrar y conectar").
PortalPage {
    id: segue

    property string appName
    property string computerName
    property ComputerModel quitComputerModel: null
    property string quitComputerUuid
    property var quitRunningAppFn
    property Session nextSession : null
    property string nextAppName : ""
    property var nextStreamProperties: ({})
    property string errorText: ""
    property Session closingSession: null
    property bool quitAfter: false

    readonly property bool hideHeader: true
    objectName: computerName

    lit: errorText === ""
    title: errorText === "" ? computerName : qsTr("Couldn't close %1").arg(appName)
    status: errorText === "" ? qsTr("Closing %1…").arg(appName) : ""
    detail: errorText
    secondaryText: errorText === "" ? "" : qsTr("Back")
    onSecondaryClicked: stackView.pop()

    Connections {
        target: segue.closingSession
        function onSessionFinished(result) {
            SdlGamepadKeyNavigation.enable()
            window.visible = true
            if (segue.quitAfter) Qt.quit()
            else stackView.pop()
        }
    }

    function quitAppCompleted(error)
    {
        if (error !== undefined) {
            console.error(error)
            errorText = error
            focusDefault()
            return
        }

        // If we're supposed to launch another app after this, do so now
        if (nextSession !== null) {
            var props = Object.assign({ "appName": nextAppName, "session": nextSession }, nextStreamProperties)
            stackView.replace(segue, "qrc:/gui/StreamSegue.qml", props, StackView.Immediate)
        }
        else {
            // Exit this view
            stackView.pop()
        }
    }

    StackView.onActivated: {
        // A disconnected stream quits its host app in deferred Session cleanup.
        // That path emits sessionFinished, not quitAppCompleted.
        if (closingSession) return
        // Connect the quit completion signal
        ComputerManager.quitAppCompleted.connect(quitAppCompleted)

        // Start the quit operation if requested
        if (quitComputerModel) {
            var index = quitComputerModel.indexOfUuid(quitComputerUuid)
            if (index >= 0) quitComputerModel.quitRunningApp(quitComputerUuid)
            else quitAppCompleted(qsTr("This computer is no longer available."))
        }
        else if (quitRunningAppFn) {
            quitRunningAppFn()
        }
    }

    StackView.onDeactivating: {
        if (closingSession) return
        // Disconnect the signal
        ComputerManager.quitAppCompleted.disconnect(quitAppCompleted)
    }
}
