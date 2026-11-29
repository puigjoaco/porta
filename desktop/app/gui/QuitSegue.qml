import QtQuick
import QtQuick.Controls

import ComputerManager 1.0
import Session 1.0
import PortaTheme 1.0

// "Cerrando <app>…" on the portal page; continues to the next stream if one
// was requested (e.g. "Cerrar y conectar").
PortalPage {
    id: segue

    property string appName
    property string computerName
    property var quitRunningAppFn
    property Session nextSession : null
    property string nextAppName : ""
    property var nextStreamProperties: ({})
    property string errorText: ""

    readonly property bool hideHeader: true
    objectName: computerName

    lit: errorText === ""
    title: errorText === "" ? computerName : qsTr("Couldn't close %1").arg(appName)
    status: errorText === "" ? qsTr("Closing %1…").arg(appName) : ""
    detail: errorText
    secondaryText: errorText === "" ? "" : qsTr("Back")
    onSecondaryClicked: stackView.pop()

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
            var component = Qt.createComponent("StreamSegue.qml")
            var props = Object.assign({ "appName": nextAppName, "session": nextSession }, nextStreamProperties)
            stackView.replace(segue, component.createObject(stackView, props), StackView.Immediate)
        }
        else {
            // Exit this view
            stackView.pop()
        }
    }

    StackView.onActivated: {
        // Connect the quit completion signal
        ComputerManager.quitAppCompleted.connect(quitAppCompleted)

        // Start the quit operation if requested
        if (quitRunningAppFn) {
            quitRunningAppFn()
        }
    }

    StackView.onDeactivating: {
        // Disconnect the signal
        ComputerManager.quitAppCompleted.disconnect(quitAppCompleted)
    }
}
