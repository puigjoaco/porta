pragma Singleton
import QtQuick
QtObject {
    property bool microphone:true
    property bool camera:true
    property string cameraDevice:""
    property string startupHost:""
    property bool autoAdjustBitrate:true
    property bool autoResolution: false
    property bool autoFps: false
    property bool enableVsync: false
    property bool gameOptimizations: false
    property bool playAudioOnHost: false
    property bool multiController: false
    property bool enableMdns: false
    property bool quitAppAfter: false
    property bool absoluteMouseMode: false
    property bool absoluteTouchMode: false
    property bool framePacing: false
    property bool connectionWarnings: false
    property bool configurationWarnings: false
    property bool richPresence: false
    property bool gamepadMouse: false
    property bool detectNetworkBlocking: false
    property bool showPerformanceOverlay: false
    property bool enableHdr: false
    property bool enableYUV444: false
    property bool swapMouseButtons: false
    property bool muteOnFocusLoss: false
    property bool backgroundGamepad: false
    property bool reverseScrollDirection: false
    property bool swapFaceButtons: false
    property bool keepAwake: false
    property bool desktopGestures: false
    property bool hasPaired: false
    property bool unlockBitrate: false
    property int width: 1920
    property int height: 1080
    property int fps: 60
    property int bitrateKbps: 20000
    property int audioConfig: 0
    property int videoCodecConfig: 0
    property int videoDecoderSelection: 0
    property int rendererSelection: 0
    property int windowMode: 0
    property int recommendedFullScreenMode: 0
    property int uiDisplayMode: 0
    property int language: 0
    property int captureSysKeysMode: 0
    property int saves: 0
    enum Enums { AC_STEREO, AC_51_SURROUND, AC_71_SURROUND, VCC_AUTO, VCC_FORCE_H264, VCC_FORCE_HEVC, VCC_FORCE_AV1, VDS_AUTO, VDS_FORCE_HARDWARE, VDS_FORCE_SOFTWARE, RS_AUTO, RS_VULKAN, RS_METAL, RS_AVSBDL, WM_FULLSCREEN, WM_FULLSCREEN_DESKTOP, WM_WINDOWED, UI_WINDOWED, UI_MAXIMIZED, UI_FULLSCREEN, CSK_FULLSCREEN, CSK_ALWAYS, CSK_OFF, LANG_AUTO, LANG_ES, LANG_EN }
    function nativeResolution() { return Qt.size(1920,1080) }
    function nativeRefreshRate() { return 60 }
    function recommendedBitrate(w,h,f,yuv) { return Math.round(w*h*f/10000) }
    function resetToDefaults() {}
    function retranslate() {}
    function cameraDevices(){return [{text:qsTr("Automatic"),value:""},{text:"Integrated Camera",value:"description:Integrated Camera"}]}
    function save(){saves++}
}
