pragma Singleton
import QtQuick
ListModel {
    property string activeSerial: ""
    property string lastError: ""
    property string errorSerial: ""
    function startDiscovery() {}
    function stopDiscovery() {}
    function close() {}
    signal activeChanged()
    signal errorChanged()
}
