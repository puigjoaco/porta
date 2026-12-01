import QtQuick
import QtQuick.Controls
import QtTest
import PortaTheme 1.0
import SystemProperties 1.0
import ComputerModel 1.0
import ComputerManager 1.0
import "../../app/gui"

Item {
    id:window
    width:1280;height:800
    property var portalOrigin:({x:730,y:197,width:192,height:254})
    property alias hostController:host
    function homeView(){return {deviceRows:window.devices,pairedComputers:function(){return [{name:"torre",uuid:"torre"}]}}}
    function showSnackbar(){}
    function goBack(){}
    QtObject {
        id:host
        property bool enabled:false
        property bool installed:true
        property bool incoming:false
        property bool pending:false
        property string controllerName:"Portátil MSI"
        property string computerName:"Galaxy Book"
        property string error:""
        property string errorCode:""
        function setEnabled(value){enabled=value}
        property bool localControl:true
        property var pairings:[]
        property var linkedClients:[]
        property string lastAction:""
        property string lastCode:""
        signal changed()
        signal actionFinished(string action,bool success)
        function approvePairing(id,code,name){lastAction="pairing.approve";lastCode=code;pending=true}
        function rejectPairing(id){lastAction="pairing.reject";pairings=[];changed();actionFinished(lastAction,true)}
        function removeClient(id){lastAction="clients.remove";linkedClients=[];changed();actionFinished(lastAction,true)}
        function disconnectClient(){lastAction="session.end";incoming=false;actionFinished(lastAction,true)}
    }
    Rectangle {anchors.fill:parent;color:Porta.bg}
    property string scene:"home"
    property var devices:[
        {key:"torre",name:"torre",mode:"open",smallMode:"lit",status:qsTranslate("PcView","Online · Same network"),action:qsTranslate("PcView","Connect"),actionKind:"go",lastUsedText:"Hoy, 09:41"},
        {key:"laptop",name:"Portátil MSI",mode:"open",smallMode:"lit",status:qsTranslate("PcView","Online · Remote"),action:qsTranslate("PcView","Connect"),actionKind:"go"},
        {key:"office",name:"Oficina",mode:"off",smallMode:"off",status:qsTranslate("PcView","Off"),action:qsTranslate("PcView","Turn on"),actionKind:"solid",lastUsedText:"Ayer, 18:20"},
        {key:"mini",name:"mini-pc",mode:"dashed",smallMode:"dashed",status:qsTranslate("PcView","Not paired"),action:qsTranslate("PcView","Pair"),actionKind:"solid"},
        {key:"phone",phone:true,name:"Galaxy S24",mode:"open",smallMode:"lit",status:qsTranslate("PcView","Ready · Wi-Fi"),action:qsTranslate("PcView","Connect"),actionKind:"go"},
        {key:"prompt",phone:true,name:"Galaxy Tab",mode:"wait",smallMode:"lit",status:qsTranslate("PcView","Accept the prompt on the phone"),action:"",actionKind:"solid"},
        {key:"perm",phone:true,name:"Moto g",mode:"attn",smallMode:"attn",status:qsTranslate("PcView","Permission needed"),action:qsTranslate("PcView","See how"),actionKind:"solid"}
    ]
    PortaHeader {id:header;width:parent.width;height:implicitHeight;visible:!portal.visible;computerName:host.computerName;hosting:host.enabled;settings:scene.indexOf("settings")>=0}
    ControlledBanner {id:banner;x:16;y:header.height;width:parent.width-32;height:implicitHeight;visible:host.incoming;controllerName:host.controllerName;onDisconnectRequested:host.disconnectClient()}
    HomeSurface {id:home;x:0;y:header.height+(banner.visible?banner.height+12:0);width:parent.width;height:parent.height-y;visible:scene.indexOf("settings")<0&&!portal.visible;devices:scene==="empty"?[]:scene==="phoneopen"?window.devices.map(function(d){if(d.key!=="phone")return d;var copy=Object.assign({},d);copy.status=qsTranslate("PcView","Open in its own window");copy.action=qsTranslate("PcView","Close");copy.actionKind="solid";return copy}):window.devices;selectedKey:"torre";blocked:host.incoming;controllerName:host.controllerName}
    Loader {id:settings;anchors.left:parent.left;anchors.right:parent.right;anchors.top:header.bottom;anchors.topMargin:banner.visible?banner.height+12:0;anchors.bottom:parent.bottom;active:scene.indexOf("settings")>=0;source:"../../app/gui/SettingsView.qml"}
    PairingDialog {id:pairing;anchors.fill:parent;visible:scene==="pair"||scene==="enterpin";computerName:"mini-pc";pin:"1234";enterCode:scene==="enterpin"}
    IncomingPairing {id:incomingPairing;host:window.hostController;z:100}
    ComputerModel {id:pairingModel}
    StackView {id:stackView;anchors.fill:parent;visible:scene==="pairingLifecycle";initialItem:Item {}}
    PortalPage {id:portal;anchors.fill:parent;visible:scene==="connecting"||scene==="error";title:scene==="error"?qsTranslate("PhoneSegue","Could not open %1").arg("torre"):"torre";skipOpening:true;lit:scene!=="error";primaryText:scene==="error"?qsTranslate("DesktopSegue","Retry"):"";secondaryText:scene==="error"?qsTranslate("PhoneSegue","Back"):qsTranslate("PairingDialog","Cancel");detail:scene==="error"?"Revisa que torre esté encendido y conectado a internet.":""}
    TestCase {
        name:"PortaRedesign";when:windowShown
        function init(){host.pairings=[];host.linkedClients=[];host.pending=false;host.error="";host.changed();scene="home";host.incoming=false;host.enabled=false;home.selectedKey="torre";window.width=1280;window.height=800;Porta.appearance="dark"}
        function test_keyboard(){home.forceActiveFocus();keyClick(Qt.Key_Down);compare(home.selectedKey,"laptop");keyClick(Qt.Key_Up);compare(home.selectedKey,"torre")}
        function test_keyboard_from_device_row_and_button(){
            var row=findChild(home,"deviceRow_torre"),button=findChild(home,"deviceAction_torre")
            verify(row);verify(button);row.forceActiveFocus();verify(row.activeFocus)
            keyClick(Qt.Key_Down);compare(home.selectedKey,"laptop")
            keyClick(Qt.Key_Up);compare(home.selectedKey,"torre")
            button.forceActiveFocus();verify(button.activeFocus)
            keyClick(Qt.Key_Down);compare(home.selectedKey,"laptop")
            keyClick(Qt.Key_Up);compare(home.selectedKey,"torre")
            // Down then Enter activates the newly selected device, from both row controls.
            for (var start of [row, button]) {
                home.selectedKey="torre";actions.clear();start.forceActiveFocus()
                keyClick(Qt.Key_Down);compare(home.selectedKey,"laptop")
                verify(findChild(home,"deviceRow_laptop").activeFocus)
                keyClick(Qt.Key_Return);compare(actions.count,1);compare(actions.signalArguments[0][0].key,"laptop")
            }
        }
        SignalSpy {id:actions;target:home;signalName:"action"}
        SignalSpy {id:pairCancels;target:pairing;signalName:"cancelRequested"}
        function test_pairing_removed_page_ignores_late_result(){
            scene="pairingLifecycle"
            var component=Qt.createComponent("../../app/gui/PairingView.qml")
            compare(component.status,Component.Ready,component.errorString())
            var page=component.createObject(window,{computerName:"Peer",computerUuid:"peer",computerIndex:0,computerModel:pairingModel})
            stackView.push(page,StackView.Immediate);tryCompare(page,"waiting",true)
            var cancelled=pairingModel.cancellations
            stackView.pop(null,StackView.Immediate);compare(page.abandoned,true);compare(page.connected,false)
            compare(pairingModel.cancellations,cancelled+1)
            var later=Qt.createQmlObject('import QtQuick;Item {}',window)
            stackView.push(later,StackView.Immediate)
            pairingModel.pairingResult("peer",ComputerManager.PR_PAIRED)
            compare(stackView.currentItem,later);compare(stackView.depth,2)
            stackView.pop(null,StackView.Immediate);page.destroy();later.destroy()
        }
        function test_pairing_pending_cancel_and_card_pointer(){
            scene="pair";wait(20);pairing.busy=true;pairCancels.clear()
            var cancel=findChild(pairing,"cancelPairing"),card=findChild(pairing,"pairingCard")
            verify(cancel.enabled);mouseClick(card,20,20);compare(pairCancels.count,0)
            mouseClick(cancel);compare(pairCancels.count,1);pairing.busy=false
        }
        function test_pairing_focus_containment_and_restore(){
            var search=findChild(home,"searchDevices");search.forceActiveFocus();verify(search.activeFocus)
            scene="enterpin";wait(30)
            var input=findChild(pairing,"pairingCodeInput");verify(input.activeFocus)
            for(var i=0;i<12;i++){keyClick(Qt.Key_Tab);verify(!search.activeFocus)}
            input.text="12";pairing.cancel();verify(pairing.confirmLeaving);verify(!input.activeFocus)
            scene="home";wait(30);verify(search.activeFocus);verify(!input.activeFocus);pairing.reset()
        }
        function test_search_keyboard(){var search=findChild(home,"searchDevices");verify(search);search.forceActiveFocus();keyClick(Qt.Key_Down);compare(home.selectedKey,"laptop");search.text="OFÍCINA";compare(home.filtered.length,1);compare(home.filtered[0].key,"office");search.text=""}
        function test_fast_connection_finishes_opening(){
            SystemProperties.reducedMotion=false
            var component=Qt.createComponent("../../app/gui/PortalPage.qml")
            var overlay=component.createObject(window,{width:1280,height:800,startRect:window.portalOrigin})
            wait(100);overlay.cross();compare(overlay.phase,"opening")
            tryCompare(overlay,"phase","through",1200);compare(overlay.progress,1)
            overlay.destroy();SystemProperties.reducedMotion=true
        }
        function test_cancel_mid_opening(){
            SystemProperties.reducedMotion=false
            var component=Qt.createComponent("../../app/gui/PortalPage.qml")
            var overlay=component.createObject(window,{width:1280,height:800,startRect:window.portalOrigin})
            verify(overlay!==null);wait(220);var current=overlay.progress;verify(current>0&&current<1)
            var closed=false;overlay.closeToHome(function(){closed=true});verify(Math.abs(overlay.progress-current)<0.02)
            tryVerify(function(){return closed},1000);compare(overlay.progress,0);overlay.destroy();SystemProperties.reducedMotion=true
        }
        function test_blocked(){actions.clear();host.incoming=true;compare(home.blocked,true);compare(banner.visible,true);home.activate();compare(actions.count,0)}
        function test_geometry_resize(){scene="connecting";wait(50);var initial=portal.finalWidth;window.width=420;window.height=880;wait(50);compare(portal.finalWidth,386);verify(initial>portal.finalWidth);compare(portal.height,880)}
        function test_reduced_cancel(){scene="connecting";portal.progress=0.43;var closed=false;portal.closeToHome(function(){closed=true});tryVerify(function(){return closed});compare(portal.progress,0)}
        function test_incoming_approve_failure_and_success(){
            host.pairings=[{id:"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",name:"Peer"}];host.changed()
            compare(incomingPairing.visible,true);compare(incomingPairing.enterCode,true)
            var input=findChild(incomingPairing,"pairingCodeInput"),submit=findChild(incomingPairing,"submitPairing")
            verify(input);verify(submit);compare(submit.enabled,false)
            input.text="12";compare(submit.enabled,false)
            input.text="1234";compare(submit.enabled,true)
            submit.clicked();compare(host.lastAction,"pairing.approve");compare(host.lastCode,"1234");compare(incomingPairing.busy,true)
            compare(incomingPairing.cancellable,false)
            var cancel=findChild(incomingPairing,"cancelPairing")
            compare(cancel.enabled,false);verify(incomingPairing.busyMessage.indexOf("cancelled")>=0)
            incomingPairing.cancel();compare(incomingPairing.confirmLeaving,false)
            keyClick(Qt.Key_Escape);compare(host.lastAction,"pairing.approve")
            compare(incomingPairing.visible,true)
            host.pending=false;host.error="Try again";host.actionFinished("pairing.approve",false)
            compare(incomingPairing.error,"Try again");compare(incomingPairing.visible,true)
            submit.clicked();host.pending=false;host.pairings=[];host.actionFinished("pairing.approve",true);host.changed()
            compare(incomingPairing.visible,false);compare(input.text,"")
        }
        function test_incoming_reject_and_linked_remove(){
            host.pairings=[{id:"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",name:"Other"}];host.changed()
            findChild(incomingPairing,"cancelPairing").clicked();compare(host.lastAction,"pairing.reject");compare(incomingPairing.visible,false)
            host.enabled=true;host.linkedClients=[{uuid:"client",name:"Peer"}];scene="settings";wait(40)
            var remove=findChild(settings.item,"removeLinkedClient");verify(remove);remove.clicked()
            compare(host.lastAction,"clients.remove");compare(host.linkedClients.length,0)
        }
        function test_disconnect(){host.incoming=true;banner.disconnectRequested();compare(host.lastAction,"session.end");compare(host.incoming,false)}
        function test_shimmer_motion_and_reduction(){
            scene="empty";SystemProperties.reducedMotion=false;wait(60)
            var shimmer=findChild(home,"skeletonShimmer");verify(shimmer);verify(shimmer.width>0,"shimmer widths: "+[shimmer.width,shimmer.parent.width,shimmer.parent.parent.width,shimmer.parent.parent.parent.width]);var x=shimmer.x
            wait(120);verify(shimmer.x!==x)
            SystemProperties.reducedMotion=true;compare(shimmer.visible,false)
        }
        function test_screenshots(){
            var scenes=["linkedsettings","incoming","home","offline","unpaired","phone","phoneopen","phoneprompt","phoneperm","empty","busy","settings","hoston","busysettings","pair","enterpin","connecting","error"]
            for(var theme of ["dark","light"]){
                Porta.appearance=theme
                for(var size of ["desktop","narrow"]){
                    window.width=size==="desktop"?1280:420;window.height=size==="desktop"?800:880
                    for(var sc of scenes){
                        host.linkedClients=sc==="linkedsettings"?[{uuid:"peer",name:"Portátil MSI"},{uuid:"phone",name:"Galaxy S24"}]:[]
                        host.pairings=sc==="incoming"?[{id:"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",name:"mini-pc"}]:[];host.changed()
                        host.incoming=sc==="busy"||sc==="busysettings";host.enabled=sc==="hoston"||sc==="busysettings"||sc==="linkedsettings"
                        scene=sc==="hoston"||sc==="linkedsettings"?"settings":sc
                        home.selectedKey=sc==="offline"?"office":sc==="unpaired"?"mini":sc==="phone"||sc==="phoneopen"?"phone":sc==="phoneprompt"?"prompt":sc==="phoneperm"?"perm":"torre"
                        if(sc==="connecting"){portal.phase="waiting";portal.progress=1;portal.backdrop=1;portal.angle=88;portal.illumination=1}
                        if(sc==="enterpin") pairing.forceActiveFocus()
                        Porta.appearance=theme
                        wait(60)
                        var out=captureDirectory+"/"+sc+"-"+theme+"-"+size+".png"
                        var shot=grabImage(window);verify(shot.width>0);shot.save(out)
                    }
                }
            }
        }
    }
}
