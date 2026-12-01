import QtQuick
import QtQuick.Controls
import ComputerManager 1.0
import ComputerModel 1.0
import StreamingPreferences 1.0
import PortaTheme 1.0
FocusScope {
    id:page
    property int computerIndex
    property string computerName
    property string computerUuid
    property ComputerModel computerModel
    property bool enterCode:false
    property bool abandoned:false
    property bool started:false
    property bool waiting:false
    property bool connected:false
    property int pendingResult:-1
    readonly property bool hideHeader:false
    objectName:qsTr("Pair")
    function startPairing(code){
        if(abandoned||waiting)return
        var index=computerModel.indexOfUuid(computerUuid)
        if(index<0){dialog.error=qsTr("This computer is no longer available.");return}
        waiting=true;pendingResult=-1;dialog.error="";computerModel.pairComputer(index,code)
    }
    function cleanup(){
        abandoned=true
        if(connected){computerModel.pairingResult.disconnect(handleResult);connected=false}
        if(waiting){waiting=false;computerModel.cancelPairing(computerUuid)}
    }
    function leave(){cleanup();stackView.pop(null,StackView.Immediate)}
    function handleBack(){dialog.cancel()}
    function handleResult(uuid,result){
        if(abandoned||uuid!==computerUuid||!waiting)return
        waiting=false
        pendingResult=result
        applyResult()
    }
    function applyResult(){
        if(pendingResult<0||abandoned||stackView.currentItem!==page)return false
        var result=pendingResult
        pendingResult=-1
        if(result===ComputerManager.PR_PAIRED){StreamingPreferences.hasPaired=true;StreamingPreferences.save();window.showSnackbar(qsTr("%1 is now paired").arg(computerName),"",null);abandoned=true;stackView.pop(null,StackView.Immediate)}
        else dialog.error=result===ComputerManager.PR_PIN_WRONG?qsTr("That code does not match. Check it on %1.").arg(computerName):result===ComputerManager.PR_BUSY?qsTr("%1 is pairing another device.").arg(computerName):qsTr("Could not pair. Please try again.")
        return abandoned
    }
    Component.onCompleted:{computerModel.pairingResult.connect(handleResult);connected=true}
    Component.onDestruction:cleanup()
    StackView.onRemoved:cleanup()
    StackView.onActivated: Qt.callLater(function() {
        if(abandoned || stackView.currentItem !== page || applyResult()) return
        if(!started){started=true;if(!enterCode){dialog.pin=computerModel.generatePinString();startPairing(dialog.pin)}}
        dialog.forceActiveFocus()
    })
    Rectangle {anchors.fill:parent;color:Porta.bg}
    HomeSurface {anchors.fill:parent;devices:window.homeView().deviceRows;selectedKey:computerUuid;enabled:false}
    PairingDialog {id:dialog;objectName:"pairingDialog";anchors.fill:parent;computerName:page.computerName;enterCode:page.enterCode;busy:page.waiting;onCancelRequested:page.leave();onSubmitted:code=>page.startPairing(code)}
}
