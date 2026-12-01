import QtQuick
import QtQuick.Controls

import PortaTheme 1.0

import ComputerManager 1.0

Item {
    function onSearchingComputer() {
        stageLabel.text = qsTr("Establishing connection to PC...")
    }

    function onSearchingApp() {
        stageLabel.text = qsTr("Loading app list...")
    }

    function onSessionCreated(appName, session) {
        stackView.push("qrc:/gui/StreamSegue.qml", {
            "appName": appName,
            "session": session,
            "quitAfter": true
        })
    }

    function onLaunchFailed(message) {
        errorDialog.text = message
        errorDialog.open()
        console.error(message)
    }

    function onAppQuitRequired(appName) {
        quitAppDialog.appName = appName
        quitAppDialog.open()
    }

    StackView.onActivated: {
        if (!launcher.isExecuted()) {

            launcher.searchingComputer.connect(onSearchingComputer)
            launcher.searchingApp.connect(onSearchingApp)
            launcher.sessionCreated.connect(onSessionCreated)
            launcher.failed.connect(onLaunchFailed)
            launcher.appQuitRequired.connect(onAppQuitRequired)
            launcher.execute(ComputerManager)
        }
    }

    readonly property bool hideHeader: true

    Rectangle {
        anchors.fill: parent
        color: Porta.background
    }

    Row {
        anchors.centerIn: parent
        spacing: 12

        PortaSpinner {
            id: stageSpinner
            size: 24
            anchors.verticalCenter: parent.verticalCenter
        }

        PText {
            id: stageLabel
            anchors.verticalCenter: parent.verticalCenter
            size: 16
            lineHeightPx: 24
            color: Porta.surfaceTextVariant
            wrapMode: Text.Wrap
        }
    }

    ErrorMessageDialog {
        id: errorDialog

        onClosed: {
            Qt.quit();
        }
    }

    NavigableMessageDialog {
        id: quitAppDialog
        text:qsTr("Are you sure you want to quit %1? Any unsaved progress will be lost.").arg(appName)
        standardButtons: Dialog.Yes | Dialog.No
        property string appName : ""

        function quitApp() {
            var params = {"appName": appName, "quitRunningAppFn": function() { launcher.quitRunningApp() }}
            stackView.push("qrc:/gui/QuitSegue.qml", params)
        }

        onAccepted: quitApp()
        onRejected: Qt.quit()
    }
}
