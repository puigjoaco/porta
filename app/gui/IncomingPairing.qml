import QtQuick
import PortaTheme 1.0

PairingDialog {
    id: dialog
    required property var host
    property var request: null
    property string approvingName: ""
    signal paired(string name)
    anchors.fill: parent
    visible: request !== null
    enterCode: true
    busy: host.pending
    cancellable: !host.pending
    busyMessage: qsTr("A host action is in progress. Submitted approval cannot be cancelled. Wait for it to finish.")
    computerName: request ? request.name || request.address || qsTr("Device") : ""
    function updateRequest() {
        if (host.pending) return
        var list=host.pairings
        // Keep the selected request stable while another one arrives.
        var next=null
        if(request) for(var item of list) if(item.id===request.id) next=item
        if(!next && list.length) next=list[0]
        if((request ? request.id : "")!==(next ? next.id : "")) {
            reset(); request=next
            if(next) forceActiveFocus()
        }
    }
    Component.onCompleted: updateRequest()
    onSubmitted:function(code) {
        confirmLeaving=false
        approvingName=computerName
        host.approvePairing(request.id,code,computerName)
    }
    onCancelRequested:if(request&&!host.pending)host.rejectPairing(request.id)
    Connections {
        target:dialog.host
        function onChanged(){dialog.updateRequest()}
        function onActionFinished(action,success){
            if(action==="pairing.approve") {
                if(success){dialog.request=null;dialog.reset();dialog.paired(dialog.approvingName)}
                else dialog.error=dialog.host.errorCode==="action_failed" ? qsTr("That code does not match. Check it on %1.").arg(dialog.computerName) : dialog.host.error
            }
            if(action==="pairing.reject"&&success){dialog.request=null;dialog.reset()}
        }
    }
}
