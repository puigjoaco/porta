import QtQuick
import QtQuick.Controls
import QtQuick.Window
import QtTest
import ComputerModel 1.0
import ComputerManager 1.0
import AppModel 1.0
import Session 1.0
import StreamingPreferences 1.0
import SystemProperties 1.0
import PortaTheme 1.0
import "../../app/gui"

Item {
    id: window
    width: 1280; height: 800
    property bool isGuiLaunch: true
    property bool pollingActive: false
    property bool clearOnBack: false
    property var portalOrigin: ({x:700,y:180,width:192,height:254})
    property var rows: []
    property var overrideHome: null
    property var removedPage: null
    property var leaseProbe: null
    property int toasts: 0
    property alias hostController: host
    Component { id: sessionLeaseComponent; SessionLease {} }
    function holdSession(session) { return sessionLeaseComponent.createObject(window, {session: session}) }
    function homeView() { return overrideHome || homeData }
    function showSnackbar() { toasts++ }
    function goBack() { stackView.pop() }
    QtObject {
        id: homeData
        property var deviceRows: []
        property alias computerModel: computerModel
        function dataAt(index) { return window.rows[index] || null }
        function pairedComputers() { return [] }
    }
    QtObject {
        id: host
        property bool enabled: false
        property bool installed: true
        property bool incoming: false
        property bool pending: false
        property string computerName: "Local"
        property string controllerName: ""
        property string error: ""
        property var linkedClients: []
        function setEnabled(value) { enabled=value }
    }
    ComputerModel { id: computerModel }
    AppModel { id: appProbe }
    Component { id: sessionComponent; Session {} }
    Component { id: placeholder; Item {} }
    HomeSurface {
        id: home; anchors.fill: parent; visible: stackView.depth === 1
        devices: [{key:"tower",name:"Tower",mode:"open",smallMode:"lit",status:"Online",action:"Connect",actionKind:"go"},
                  {key:"office",name:"Office",mode:"open",smallMode:"lit",status:"Online",action:"Connect",actionKind:"go"}]
    }
    StackView { id: stackView; anchors.fill: parent; initialItem: Item {} }
    SignalSpy { id: actions; target:home; signalName:"action" }
    SignalSpy { id: quits; target:testQmlEngine; signalName:"quit" }
    TestCase {
        name: "PortaReviewRegressions"
        when: windowShown
        function init() {
            tryCompare(stackView,"busy",false)
            stackView.pop(null,StackView.Immediate)
            wait(1)
            overrideHome=null; rows=[]; computerModel.uuids=["peer"]
            toasts=0; home.selectedKey="tower"
            findChild(home,"searchDevices").text=""
            window.width=1280; window.height=800
            SystemProperties.reducedMotion=true
            StreamingPreferences.hasPaired=false
            StreamingPreferences.startupHost=""; StreamingPreferences.quitAppAfter=false
            isGuiLaunch=true; window.visible=true; quits.clear()
            StreamingPreferences.autoResolution=true; StreamingPreferences.autoFps=true
        }
        function cleanup() { tryCompare(stackView,"busy",false); stackView.pop(null,StackView.Immediate); tryCompare(stackView,"busy",false); wait(1) }
        function hostRow(uuid,unknown) {
            return {uuid:uuid,name:uuid,online:true,paired:false,statusUnknown:unknown,wakeable:false}
        }
        function desktop() {
            return stackView.push("qrc:/gui/DesktopSegue.qml",{
                computerIndex:0,computerUuid:"z",computerName:"Z",computerModel:computerModel
            },StackView.Immediate)
        }
        function test_D3_1_uuid_survives_discovery_reordering() {
            rows=[hostRow("z",true)];computerModel.uuids=["z"]
            var page=desktop()
            compare(findChild(page,"desktopApps").initializedRow,0)
            rows=[hostRow("a",false),hostRow("z",false)];computerModel.uuids=["a","z"]
            tryCompare(stackView.currentItem,"computerUuid","z")
            tryVerify(function(){return stackView.currentItem!==page})
            compare(stackView.currentItem.computerUuid,"z")
            compare(computerModel.pairedRow,1)
        }
        function test_D3_1_pairing_resolves_uuid_at_submission() {
            var page=stackView.push("qrc:/gui/PairingView.qml",{
                computerIndex:0,computerName:"Peer",computerUuid:"peer",computerModel:computerModel,enterCode:true
            },StackView.Immediate)
            computerModel.uuids=["earlier","peer"]
            page.startPairing("1234");compare(computerModel.pairedRow,1)
        }
        function test_D3_2_search_activates_only_filtered_results() {
            var search=findChild(home,"searchDevices")
            search.text="office";compare(home.selectedKey,"office")
            actions.clear();home.activate();compare(actions.count,1);compare(actions.signalArguments[0][0].key,"office")
            search.text="no matches";compare(home.selected,null);compare(home.selectedKey,"")
            actions.clear();home.activate();compare(actions.count,0)
            search.text="";verify(home.selected!==null)
        }
        function test_startup_selection_reconciliation_data() {
            return [{tag:"opted_in",optedIn:true,userAction:"",guiLaunch:true},
                    {tag:"disabled",optedIn:false,userAction:"",guiLaunch:true},
                    {tag:"user_selection",optedIn:true,userAction:"select",guiLaunch:true},
                    {tag:"user_search",optedIn:true,userAction:"search",guiLaunch:true},
                    {tag:"cli_launch",optedIn:true,userAction:"",guiLaunch:false}]
        }
        function test_startup_selection_reconciliation(data) {
            // startupHost is exposed by the backend only after startuphostOptIn
            // migration. Empty is the disabled/default preference.
            StreamingPreferences.startupHost=data.optedIn ? "startup" : ""
            isGuiLaunch=data.guiLaunch
            var page=stackView.push("qrc:/gui/PcView.qml",{},StackView.Immediate)
            overrideHome=page
            page.computerModel.fixtureRows=[
                {uuid:"startup",name:"Startup",online:true,paired:true,statusUnknown:false,
                 wakeable:false,serverSupported:true,waking:false,route:1,lastUsed:1,detailsMap:{}},
                {uuid:"recent",name:"Recent",online:true,paired:true,statusUnknown:false,
                 wakeable:false,serverSupported:true,waking:false,route:1,lastUsed:2,detailsMap:{}}
            ]
            page.refreshDevices()
            compare(page.deviceRows.length,2)
            compare(page.startupHandled,false,"Initial population must not count as user interaction")
            var recent=findChild(page,"deviceRow_recent")
            verify(recent);compare(recent.selected,true)
            if(data.userAction==="select") {
                recent.forceActiveFocus();keyClick(Qt.Key_Up)
                compare(page.startupHandled,true)
            } else if(data.userAction==="search") {
                var search=findChild(page,"searchDevices")
                search.forceActiveFocus();keyClick(Qt.Key_S)
                compare(page.startupHandled,true)
            }
            if(data.optedIn && data.guiLaunch && data.userAction==="") {
                tryVerify(function(){return stackView.currentItem!==page})
                compare(stackView.currentItem.computerUuid,"startup")
                compare(page.startupHandled,true)
            } else {
                wait(600)
                compare(stackView.currentItem,page)
                compare(stackView.depth,2)
            }
        }
        function test_D3_3_pairing_result_while_inactive_data() {
            return [{tag:"success",result:ComputerManager.PR_PAIRED},
                    {tag:"wrong",result:ComputerManager.PR_PIN_WRONG},
                    {tag:"busy",result:ComputerManager.PR_BUSY}]
        }
        function test_D3_3_pairing_result_while_inactive(data) {
            var page=stackView.push("qrc:/gui/PairingView.qml",{
                computerIndex:0,computerName:"Peer",computerUuid:"peer",computerModel:computerModel
            },StackView.Immediate)
            tryCompare(page,"waiting",true)
            var settings=stackView.push(placeholder,{},StackView.Immediate)
            computerModel.pairingResult("peer",data.result)
            compare(stackView.currentItem,settings);compare(page.waiting,false)
            compare(StreamingPreferences.hasPaired,false)
            stackView.pop(StackView.Immediate)
            if(data.result===ComputerManager.PR_PAIRED) {
                tryCompare(stackView,"depth",1);compare(StreamingPreferences.hasPaired,true);compare(toasts,1)
            } else {
                compare(stackView.currentItem,page)
                var dialog=findChild(page,"pairingDialog")
                verify(dialog!==null)
                tryCompare(page,"pendingResult",-1)
                verify(dialog.error!=="")
                page.startPairing("1234");compare(page.waiting,true)
            }
        }
        function test_D3_4_connection_resumes_after_settings() {
            rows=[hostRow("z",true)];computerModel.uuids=["z"]
            var page=desktop()
            verify(findChild(page,"desktopPoll").running)
            stackView.push(placeholder,{},StackView.Immediate)
            compare(findChild(page,"desktopPoll").running,false)
            rows=[hostRow("z",false)]
            stackView.pop(StackView.Immediate)
            tryVerify(function(){return stackView.currentItem!==page})
            compare(stackView.currentItem.computerUuid,"z");compare(computerModel.pairedRow,0)
        }
        function test_D3_4_deadline_resumes_after_settings() {
            rows=[hostRow("z",true)];computerModel.uuids=["z"]
            var page=desktop()
            stackView.push(placeholder,{},StackView.Immediate)
            page.attemptStart=Date.now()-16000
            stackView.pop(StackView.Immediate)
            tryCompare(page,"failureKind",Session.FK_NO_RESPONSE)
        }
        function test_D3_5_stack_owns_desktop_and_app_model() {
            rows=[hostRow("z",true)];computerModel.uuids=["z"]
            var count=appProbe.liveInstances()
            for(var i=0;i<4;i++) {
                removedPage=desktop()
                compare(appProbe.liveInstances(),count+1)
                stackView.pop(null,StackView.Immediate)
                tryVerify(function(){return removedPage===null})
                tryVerify(function(){return appProbe.liveInstances()===count})
            }
        }
        function test_D3_5_retry_survives_replaced_desktop() {
            rows=[hostRow("z",true)];computerModel.uuids=["z"]
            var page=desktop()
            var count=appProbe.liveInstances()
            page.startStream(false)
            var stream=stackView.currentItem
            tryVerify(function(){return appProbe.liveInstances()===count-1})
            stream.showingFailure=true;stream.failureKind=Session.FK_OTHER
            stream.primaryClicked()
            compare(stackView.currentItem.computerUuid,"z")
            verify(findChild(stackView.currentItem,"desktopApps"))
        }
        function test_D3_6_focus_revealed_data() { return [{tag:"narrow",width:420,height:560},{tag:"desktop",width:1000,height:560}] }
        function test_D3_6_focus_revealed(data) {
            window.width=data.width;window.height=data.height
            var page=stackView.push("qrc:/gui/SettingsView.qml",{},StackView.Immediate)
            wait(20)
            var target=findChild(page,"settingsLicenses")
            target.forceActiveFocus(Qt.TabFocusReason)
            tryVerify(function(){return target.activeFocus})
            wait(20)
            var position=target.mapToItem(window,0,0)
            verify(position.y>=0,"Focus top: "+position.y)
            verify(position.y+target.height<=window.height,"Focus bottom: "+(position.y+target.height))
        }
        function test_D3_7_custom_resolution_and_fps() {
            var page=stackView.push("qrc:/gui/AdvancedSettingsView.qml",{},StackView.Immediate)
            var select=findChild(page,"resolutionSelect");verify(select.options.some(function(o){return o.value==="custom"}))
            select.activated("custom");wait(5)
            var w=findChild(page,"customWidth"),h=findChild(page,"customHeight"),save=findChild(page,"saveCustomResolution")
            w.text="0";h.text="1440";compare(save.enabled,false)
            w.text="3440x";compare(save.enabled,false)
            w.text="3440";compare(save.enabled,true);save.clicked()
            compare(StreamingPreferences.width,3440);compare(StreamingPreferences.height,1440);compare(StreamingPreferences.autoResolution,false)
            compare(StreamingPreferences.bitrateKbps,StreamingPreferences.recommendedBitrate(3440,1440,StreamingPreferences.fps,false))
            findChild(page,"fpsSelect").activated(-1);wait(5)
            var fps=findChild(page,"customFps"),fpsSave=findChild(page,"saveCustomFps")
            fps.text="0";compare(fpsSave.enabled,false)
            fps.text="75";compare(fpsSave.enabled,true);fpsSave.clicked()
            compare(StreamingPreferences.fps,75);compare(StreamingPreferences.autoFps,false)
        }
        function test_D3_8_inherited_preferences_save() {
            var page=stackView.push("qrc:/gui/AdvancedSettingsView.qml",{},StackView.Immediate)
            for(var key of ["absoluteTouchMode","swapMouseButtons","reverseScrollDirection","swapFaceButtons","multiController","gamepadMouse","backgroundGamepad","quitAppAfter","gameOptimizations","configurationWarnings","detectNetworkBlocking","richPresence","unlockBitrate"]) {
                var control=findChild(page,"preference_"+key);verify(control,key)
                var old=StreamingPreferences[key],saves=StreamingPreferences.saves
                control.checked=!old;control.toggled()
                compare(StreamingPreferences[key],!old);verify(StreamingPreferences.saves>saves)
            }
            findChild(page,"uiDisplayModeSelect").activated(StreamingPreferences.UI_FULLSCREEN)
            compare(StreamingPreferences.uiDisplayMode,StreamingPreferences.UI_FULLSCREEN)
        }
        function test_D3_9_network_action_and_results() {
            var page=stackView.push("qrc:/gui/PcView.qml",{},StackView.Immediate)
            overrideHome=page
            var tests=page.computerModel.networkTests
            findChild(page,"testNetwork").triggered()
            compare(page.computerModel.networkTests,tests+1)
            var dialog=findChild(page,"networkTestDialog")
            compare(dialog.testing,true)
            for(var code of [-1,0,5]) {
                page.computerModel.connectionTestCompleted(code,"TCP 48010")
                compare(dialog.testing,false);verify(dialog.resultText.length>10)
                if(code===5)verify(dialog.resultText.indexOf("48010")>=0)
                verify(!/Sunshine|Moonlight/.test(dialog.resultText))
            }
            dialog.close();overrideHome=null
        }
        function test_D3_10_hide_unhide_and_safeguards() {
            var page=stackView.push("qrc:/gui/AppView.qml",{computerIndex:0,computerName:"Peer"},StackView.Immediate)
            var menu=findChild(page,"appMenu"),control=findChild(page,"toggleAppHidden")
            menu.appIndex=0;menu.appHidden=false;menu.appRunning=false;menu.appDirectLaunch=false
            compare(control.enabled,true);control.triggered();compare(page.appModel.hiddenRow,0);compare(page.appModel.hiddenValue,true)
            menu.appHidden=true;control.triggered();compare(page.appModel.hiddenValue,false)
            menu.appHidden=false;menu.appRunning=true;compare(control.enabled,false)
            menu.appRunning=false;menu.appDirectLaunch=true;compare(control.enabled,false)
            menu.appHidden=true;compare(control.enabled,true)
        }
        function startAsyncSession(properties,pageProperties) {
            var session=sessionComponent.createObject(window,properties)
            var page=stackView.push("qrc:/gui/StreamSegue.qml",Object.assign({session:session,computerName:"Peer",appName:"Desktop"},pageProperties || {}),StackView.Immediate)
            return {page:page,session:session}
        }
        function test_quit_app_after_normal_disconnect_data() {
            return [{tag:"return_home",quitAfter:false},{tag:"quit_client",quitAfter:true}]
        }
        function test_quit_app_after_normal_disconnect(data) {
            StreamingPreferences.quitAppAfter=true
            var test=startAsyncSession({initializationDelay:10},{quitAfter:data.quitAfter})
            tryCompare(test.session,"starts",1)
            leaseProbe=test.page.sessionLease
            removedPage=test.page
            // Match DeferredSessionCleanupTask: quitStarting, then completion
            // only after the host app has been closed. No manager signal occurs.
            test.session.quitStarting()
            var closing=stackView.currentItem
            compare(closing.closingSession,test.session)
            compare(closing.quitAfter,data.quitAfter)
            compare(stackView.depth,2)
            tryVerify(function(){return removedPage===null})
            compare(stackView.currentItem,closing)
            compare(quits.count,0)
            ComputerManager.quitAppCompleted(undefined)
            compare(stackView.currentItem,closing)
            test.session.sessionFinished(0)
            if(data.quitAfter) compare(quits.count,1)
            else {
                tryCompare(stackView,"depth",1)
                compare(quits.count,0)
            }
            verify(leaseProbe!==null);compare(leaseProbe.session,test.session)
            compare(test.session.discards,0)
            test.session.readyForDeletion()
            tryVerify(function(){return leaseProbe===null})
            test.session.destroy()
        }
        function test_async_session_initialization_success() {
            var test=startAsyncSession({initializationDelay:50})
            compare(test.session.starts,0)
            tryCompare(test.session,"starts",1)
            compare(test.page.initialized,true)
            test.page.cancel();tryCompare(stackView,"depth",1)
            test.session.readyForDeletion();test.session.destroy()
        }
        function test_session_survives_page_until_cleanup_finishes() {
            var test=startAsyncSession({initializationDelay:10})
            tryCompare(test.session,"starts",1)
            leaseProbe=test.page.sessionLease
            verify(leaseProbe!==null)
            stackView.pop(null,StackView.Immediate)
            wait(10)
            verify(leaseProbe!==null)
            compare(leaseProbe.session,test.session)
            compare(test.session.discards,0)
            test.session.readyForDeletion()
            tryVerify(function(){return leaseProbe===null})
            test.session.destroy()
        }
        function test_session_survives_normal_end_until_cleanup_finishes() {
            var test=startAsyncSession({initializationDelay:10})
            tryCompare(test.session,"starts",1)
            leaseProbe=test.page.sessionLease
            test.session.sessionFinished(0)
            tryCompare(stackView,"busy",false);tryCompare(stackView,"depth",1)
            verify(leaseProbe!==null);compare(leaseProbe.session,test.session)
            compare(test.session.discards,0)
            test.session.readyForDeletion()
            tryVerify(function(){return leaseProbe===null})
            test.session.destroy()
        }
        function test_async_session_waits_for_reactivation() {
            var test=startAsyncSession({initializationDelay:100})
            tryCompare(test.session,"initializationCalls",1)
            stackView.push(placeholder,{},StackView.Immediate)
            wait(160);compare(test.session.starts,0)
            stackView.pop(StackView.Immediate)
            tryCompare(test.session,"starts",1)
            test.page.cancel();tryCompare(stackView,"depth",1)
            test.session.readyForDeletion();test.session.destroy()
        }
        function test_async_session_initialization_failure() {
            var test=startAsyncSession({initializationSuccess:false})
            tryCompare(test.page,"showingFailure",true)
            compare(test.session.starts,0)
            verify(test.page.launchErrorText!=="")
            test.page.handleBack();tryCompare(stackView,"busy",false);tryCompare(stackView,"depth",1);test.session.destroy()
        }
        function test_async_session_cancel_pending() {
            var test=startAsyncSession({initializationDelay:120})
            tryCompare(test.session,"initializationCalls",1)
            test.page.cancel();tryCompare(stackView,"depth",1)
            wait(160);compare(test.session.starts,0);verify(test.session.discards>0)
            test.session.destroy()
        }
        function test_async_session_remove_pending() {
            var test=startAsyncSession({initializationDelay:120})
            tryCompare(test.session,"initializationCalls",1)
            stackView.pop(null,StackView.Immediate)
            wait(160);compare(test.session.starts,0);verify(test.session.discards>0)
            test.session.destroy()
        }
    }
}
