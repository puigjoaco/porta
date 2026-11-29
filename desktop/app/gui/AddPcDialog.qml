import QtQuick
import QtQuick.Controls

import ComputerManager 1.0
import PortaTheme 1.0

// "Agregar por nombre o IP". Searching keeps the text read-only with a
// spinner in the primary button; errors show inline and keep the text.
PortaDialog {
    id: dialog

    property bool searching: false
    property string pendingAddress
    property int requestGeneration: 0
    property string activeRequestId: ""
    property string addedUuid
    // Called with the new host's UUID once it is in the list.
    property var onHostAdded: null

    titleText: qsTr("Add by name or IP")

    function submit() {
        var address = field.text.trim()
        if (address === "" || searching) {
            return
        }
        field.errorText = ""
        pendingAddress = address
        searching = true
        activeRequestId = Date.now().toString() + ":" + (++requestGeneration)
        ComputerManager.addNewHostManually(address, activeRequestId)
    }

    function handleResult(address, uuid, result, portBlocking, requestId) {
        if (!searching || requestId !== activeRequestId) {
            // Cancelled: the result is ignored.
            return
        }
        searching = false
        switch (result) {
        case ComputerManager.AR_OK:
            addedUuid = uuid
            dialog.close()
            if (onHostAdded) {
                onHostAdded(uuid)
            }
            return
        case ComputerManager.AR_NOT_FOUND:
            field.errorText = qsTr("Couldn't find “%1”").arg(pendingAddress)
            break
        case ComputerManager.AR_SERVICE_DOWN:
            field.errorText = qsTr("Porta isn't running on %1").arg(pendingAddress)
            break
        case ComputerManager.AR_INVALID:
            field.errorText = qsTr("Enter a computer name or IP address")
            break
        default:
            field.errorText = qsTr("%1 isn't responding").arg(pendingAddress)
            break
        }
        if (portBlocking) {
            field.errorText += " · " + qsTr("Blocked ports: %1.").arg("TCP 47984, 47989")
        }
        field.forceInputFocus()
    }

    Component.onCompleted: ComputerManager.manualAddResult.connect(handleResult)
    Component.onDestruction: ComputerManager.manualAddResult.disconnect(handleResult)

    onAboutToShow: {
        field.text = ""
        field.errorText = ""
        searching = false
    }
    onOpened: field.forceInputFocus()
    onClosed: {
        // Esc or a click outside discards the text (it is trivial to retype).
        searching = false
        field.text = ""
        field.errorText = ""
        stackView.forceActiveFocus()
    }

    PortaTextField {
        id: field
        width: dialog.availableWidth
        label: qsTr("Name or IP")
        reserveSupportSpace: true
        readOnly: dialog.searching
        onAccepted: dialog.submit()
        Keys.onDownPressed: dialog.focusAction(0)
        onTextChanged: if (!dialog.searching) errorText = ""
    }

    actions: [
        PortaButton {
            kind: "text"
            text: qsTr("Cancel")
            onClicked: {
                dialog.searching = false
                dialog.close()
            }
        },
        PortaButton {
            kind: "filled"
            text: dialog.searching ? qsTr("Searching") : qsTr("Add")
            busy: dialog.searching
            // While searching the button keeps its filled look and ignores clicks.
            enabled: field.text.trim() !== "" || dialog.searching
            onClicked: dialog.submit()
        }
    ]
}
