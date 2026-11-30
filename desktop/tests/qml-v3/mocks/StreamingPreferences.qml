pragma Singleton
import QtQuick
QtObject {
    property bool microphone:true
    property bool camera:true
    property string cameraDevice:""
    property string startupHost:""
    property bool autoAdjustBitrate:true
    function cameraDevices(){return [{text:qsTr("Automatic"),value:""},{text:"Integrated Camera",value:"description:Integrated Camera"}]}
    function save(){}
}
