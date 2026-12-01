pragma Singleton
import QtQuick
ListModel {
    property string activeSerial: ""
    property string lastError: ""
    property string errorSerial: ""
    property int opens: 0
    property int closes: 0
    property bool acceptOpen: true
    property string requestedSerial: ""
    function startDiscovery() {}
    function stopDiscovery() {}
    function open(serial) { ++opens; requestedSerial=serial; return acceptOpen }
    function close() { ++closes }
    signal openFinished(string serial, bool success)
    signal streamFinished(int exitCode)
    signal activeChanged()
    signal errorChanged()
}
