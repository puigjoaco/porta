pragma Singleton
import QtQuick
QtObject {
    property string colorSchemeOverride:"dark"
    property bool reducedMotion:true
    property string unmappedGamepads: "Test Gamepad"
    property string versionString: "test"
    function waitForAsyncLoad() {}
    property string licenseNotices:"Porta\nThird-party licenses"
}
