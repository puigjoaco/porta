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
    title:error===""?computerName:qsTr("Could not open %1").arg(computerName)
    lit:error===""
    detail:error
    secondaryText:error===""?qsTr("Cancel"):qsTr("Back")
    onSecondaryClicked:handleBack()
    function handleBack(){abandoned=true;launch.stop();if(opening)PhoneManager.close();closeToHome(function(){stackView.pop(null,StackView.Immediate)})}
    StackView.onRemoved:{abandoned=true;launch.stop();if(opening)PhoneManager.close()}
    StackView.onActivated:launch.start()
    Timer {
        id:launch;interval:950
        onTriggered:{
            segue.opening=true
            if(!PhoneManager.open(segue.serial)){segue.opening=false;segue.error=PhoneManager.lastError}
        }
    }
    Connections {
        target:PhoneManager
        function onOpenFinished(serial,success){
            if(segue.abandoned||!segue.opening||serial!==segue.serial)return
            segue.opening=false
            if(success)segue.closeToHome(function(){stackView.pop(null,StackView.Immediate)})
            else segue.error=PhoneManager.lastError
        }
    }
}
