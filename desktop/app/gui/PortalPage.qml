import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PortaTheme 1.0
import "qrc:/res/porta/v3/door"

FocusScope {
    id: page
    property bool lit: true
    property string title
    property bool bigTitle: lit
    property string status
    property string detail
    property string primaryText
    property string secondaryText
    property bool secondaryDestructive: false
    property bool skipOpening: false
    property int openingDuration: 900
    property double openingStarted: Date.now()
    property bool crossPending: false
    property var startRect: window.portalOrigin
    property real progress: skipOpening ? 1 : 0
    property real backdrop: skipOpening ? 1 : 0
    property real angle: 70
    property real illumination: 1
    property real throughScale: 1
    property string phase: skipOpening ? "waiting" : "opening"
    property var closeCallback: null
    readonly property bool narrow: width<=720
    readonly property real finalWidth: narrow ? Math.round(width*0.92) : Math.min(Math.round(width*0.78),760)
    readonly property real finalTop: narrow ? 40 : 56
    signal primaryClicked()
    signal secondaryClicked()
    signal crossed()
    Keys.onEscapePressed: if(secondaryText!=="") secondaryClicked()
    Keys.onBackPressed: if(secondaryText!=="") secondaryClicked()
    Component.onCompleted: {
        if(!skipOpening) opening.start()
        else angle=88
        if(!lit) fail()
    }
    onLitChanged: if(!lit) fail(); else if(phase==="error") {phase="waiting";angle=88;illumination=1}
    function fail() { opening.stop(); phase="error"; progress=1; backdrop=1; angle=0; illumination=0 }
    function closeToHome(callback) {
        if(phase==="closing") return
        opening.stop(); through.stop(); phase="closing"; closeCallback=callback; closing.start()
    }
    function cross() { if(phase==="opening"){crossPending=true;return} if(phase==="closing" || phase==="error") return; opening.stop();phase="through";through.start() }
    function focusDefault() { if(primary.visible) primary.forceActiveFocus(); else if(secondary.visible) secondary.forceActiveFocus(); else forceActiveFocus() }
    Behavior on angle { enabled:page.phase==="error" || page.phase==="waiting"; NumberAnimation { duration:Porta.reducedMotion?0:700; easing.type:Easing.BezierSpline; easing.bezierCurve:[0.75,0,0.15,1,1,1] } }
    Behavior on illumination { enabled:page.phase==="error" || page.phase==="waiting"; SequentialAnimation { PauseAnimation {duration:page.phase==="error"&&!Porta.reducedMotion?300:0} NumberAnimation {duration:Porta.reducedMotion?0:400} } }
    ParallelAnimation {
        id:opening
        NumberAnimation { target:page; property:"progress"; to:1; duration:Porta.reducedMotion?0:page.openingDuration; easing.type:Easing.BezierSpline; easing.bezierCurve:[0.75,0,0.15,1,1,1] }
        NumberAnimation { target:page; property:"angle"; to:88; duration:Porta.reducedMotion?0:page.openingDuration; easing.type:Easing.BezierSpline; easing.bezierCurve:[0.75,0,0.15,1,1,1] }
        NumberAnimation { target:page; property:"backdrop"; to:1; duration:Porta.reducedMotion?0:600 }
        onFinished: if(page.phase==="opening") {page.phase="waiting";if(page.crossPending)page.cross()}
    }
    ParallelAnimation {
        id:closing
        NumberAnimation { target:page; property:"progress"; to:0; duration:Porta.reducedMotion?0:450; easing.type:Easing.BezierSpline; easing.bezierCurve:[0.2,0.8,0.2,1,1,1] }
        NumberAnimation { target:page; property:"angle"; to:70; duration:Porta.reducedMotion?0:450 }
        SequentialAnimation { PauseAnimation {duration:Porta.reducedMotion?0:150} NumberAnimation {target:page;property:"backdrop";to:0;duration:Porta.reducedMotion?0:300} }
        onFinished: if(page.closeCallback) page.closeCallback()
    }
    SequentialAnimation {
        id:through
        ParallelAnimation {
            NumberAnimation { target:page;property:"throughScale";to:4;duration:Porta.reducedMotion?0:800;easing.type:Easing.BezierSpline;easing.bezierCurve:[0.75,0,0.15,1,1,1] }
            NumberAnimation { target:page;property:"angle";to:90;duration:Porta.reducedMotion?0:800 }
        }
        PauseAnimation {duration:Porta.reducedMotion?0:150}
        onFinished:page.crossed()
    }
    Rectangle { anchors.fill:parent; color:Porta.bg; opacity:page.backdrop }
    Item {
        anchors.fill:parent
        transform: Scale { origin.x:door.g.cx; origin.y:door.g.bf; xScale:page.throughScale; yScale:xScale }
        Image {
            source:"qrc:/res/porta/v3/light/halo-warm.png"; x:door.ox-door.ow*0.45; y:door.ofl-(door.ofl-door.ot)*0.9
            width:door.ow*1.9; height:(door.ofl-door.ot)*1.8; opacity:(Porta.dark?0.55:0.30)*page.illumination*page.backdrop
        }
        DoorArt {
            id:door; anchors.fill:parent; dark:Porta.dark; animated:!Porta.reducedMotion
            floorLine:false;showKnob:false;glow:0
            ox:(1-page.progress)*page.startRect.x+page.progress*(page.width-page.finalWidth)/2
            ot:(1-page.progress)*page.startRect.y+page.progress*page.finalTop
            ow:(1-page.progress)*page.startRect.width+page.progress*page.finalWidth
            ofl:(1-page.progress)*(page.startRect.y+page.startRect.height)+page.progress*page.height
            leafAngle:page.angle;light:page.illumination
            Accessible.ignored:true
        }
    }
    ColumnLayout {
        id:ui
        width:Math.min(page.narrow?page.width-56:560,page.width-32)
        x:(page.width-width)/2; y:page.height*0.43
        spacing:0
        visible:page.phase==="waiting" || page.phase==="error"
        PText { Layout.fillWidth:true; text:page.lit?qsTr("Same network"):qsTr("No response"); color:page.lit?Porta.accInk:Porta.attnInk; size:13.5; weight:550; horizontalAlignment:Text.AlignHCenter }
        PText { Layout.fillWidth:true; Layout.topMargin:10; text:page.lit?qsTr("Opening %1").arg(page.title):page.title; size:page.lit?(page.narrow?36:58):(page.narrow?32:46); lineHeightPx:size*1.05; weight:650; font.letterSpacing:-size*0.045; color:page.lit?Porta.accInk:Porta.ink; horizontalAlignment:Text.AlignHCenter;wrapMode:Text.Wrap }
        PText { Layout.fillWidth:true; Layout.topMargin:14; visible:page.detail!==""; text:page.detail;color:page.lit?Porta.accInk:Porta.ink2;size:15;horizontalAlignment:Text.AlignHCenter;wrapMode:Text.Wrap }
        Rectangle {
            visible:page.lit; Layout.alignment:Qt.AlignHCenter; Layout.topMargin:28; Layout.preferredWidth:page.narrow?180:220;Layout.preferredHeight:3;radius:2;color:Porta.alpha(Porta.accInk,0.2);clip:true
            Rectangle { width:(page.narrow?180:220)*0.4;height:3;color:Porta.accInk;radius:2; NumberAnimation on x { from:-(page.narrow?180:220); to:(page.narrow?180:220)*2.5;duration:1300;loops:Animation.Infinite;running:page.phase==="waiting"&&!Porta.reducedMotion;easing.type:Easing.InOutCubic } }
        }
        RowLayout {
            Layout.alignment:Qt.AlignHCenter;Layout.topMargin:36;spacing:10
            PortaButton { id:primary;visible:page.primaryText!=="";text:page.primaryText;kind:"solid";onClicked:page.primaryClicked() }
            PortaButton {
                id:secondary;visible:page.secondaryText!=="";text:page.secondaryText;kind:"ghost";implicitWidth:140
                onClicked:page.secondaryClicked()
                background:Rectangle {radius:14;color:page.lit?"#52FFFFFF":Porta.tile2;border.width:1;border.color:page.lit?Porta.alpha(Porta.accInk,0.15):Porta.edge2}
                contentItem:PText {text:secondary.text;size:15;weight:630;color:page.lit?Porta.accInk:Porta.ink;horizontalAlignment:Text.AlignHCenter}
            }
        }
    }
}
