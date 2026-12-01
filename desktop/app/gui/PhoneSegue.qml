import QtQuick
import QtQuick.Controls
import PhoneManager 1.0
PortalPage {
    id:segue
    property string serial
    property string computerName
    readonly property bool hideHeader:true
    property bool attempted:false
    property string error:""
    property bool opening:false
    property bool abandoned:false
    property bool opened:false
    property bool handedOff:false
    title:error===""?computerName:qsTr("Could not open %1").arg(computerName)
    lit:error===""
    detail:error
    secondaryText:error===""?qsTr("Cancel"):qsTr("Back")
    onSecondaryClicked:handleBack()
    function handleBack(){
        abandoned=true
        var closePhone=opening||opened
        opening=false;opened=false
        if(closePhone)PhoneManager.close()
        closeToHome(function(){stackView.pop(null,StackView.Immediate)})
    }
    StackView.onRemoved:{abandoned=true;if(opening||(opened&&!handedOff))PhoneManager.close()}
    StackView.onActivating:startOpening()
    function startOpening(){
        if(attempted||abandoned)return
        attempted=true
        opening=true
        if(!PhoneManager.open(serial)){opening=false;error=PhoneManager.lastError}
    }
    // Preparation runs during the existing door animation. A fast launch can
    // finish immediately, while the visual transition still runs to completion.
    function finishOpening(){if(opened&&!abandoned&&phase==="waiting"){handedOff=true;closeToHome(function(){stackView.pop(null,StackView.Immediate)})}}
    onPhaseChanged:finishOpening()
    Connections {
        target:PhoneManager
        function onOpenFinished(serial,success){
            if(segue.abandoned||!segue.opening||serial!==segue.serial)return
            segue.opening=false
            if(success){segue.opened=true;segue.finishOpening()}
            else segue.error=PhoneManager.lastError
        }
        function onStreamFinished(exitCode){
            if(segue.abandoned||!segue.opened||segue.phase==="closing")return
            segue.opened=false
            segue.error=PhoneManager.lastError
            if(segue.error==="")segue.closeToHome(function(){stackView.pop(null,StackView.Immediate)})
        }
    }
}
