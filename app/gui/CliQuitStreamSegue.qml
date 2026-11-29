import QtQuick
import QtQuick.Controls

import PortaTheme 1.0

import ComputerManager 1.0
import Session 1.0

Item {
    function onSearchingComputer() {
        stageLabel.text = qsTr("Establishing connection to PC...")
    }

    function onQuittingApp() {
        stageLabel.text = qsTr("Quitting app...")
    }

    function onFailure(message) {
        errorDialog.text = message
        errorDialog.open()
    }

    StackView.onActivated: {
        if (!launcher.isExecuted()) {
            launcher.searchingComputer.connect(onSearchingComputer)
            launcher.quittingApp.connect(onQuittingApp)
            launcher.failed.connect(onFailure)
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
            Qt.quit()
        }
    }
}
