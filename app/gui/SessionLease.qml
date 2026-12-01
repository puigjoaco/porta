import QtQuick
import Session 1.0

// The GUI page may be removed before the streaming worker finishes cleanup.
// Parent this lease to the window so the Session survives until readyForDeletion.
QtObject {
    id: lease
    objectName: "sessionLease"
    property Session session
    property bool released: false
    readonly property Connections completion: Connections {
        target: lease.session
        function onReadyForDeletion() { lease.release() }
    }
    function release() {
        if (released) return
        released = true
        session = null
        destroy()
    }
}
