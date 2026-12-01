import QtQuick
import QtQuick.Controls
import QtTest
import PhoneManager 1.0
import SystemProperties 1.0

Item {
    id: window
    width: 1280; height: 800
    property var portalOrigin: ({x:700,y:180,width:192,height:254})
    StackView { id: stackView; anchors.fill: parent; initialItem: Item {} }
    TestCase {
        name: "PhoneLaunchLatency"
        when: windowShown
        function init() {
            SystemProperties.reducedMotion=false
            PhoneManager.opens=0;PhoneManager.closes=0;PhoneManager.acceptOpen=true
            PhoneManager.lastError="";PhoneManager.requestedSerial=""
        }
        function cleanup() {
            stackView.pop(null,StackView.Immediate)
            wait(1)
        }
        function phone() {
            return stackView.push("qrc:/gui/PhoneSegue.qml",{serial:"FAKE",computerName:"Phone"},StackView.Immediate)
        }
        function test_launchStartsDuringAnimationAndSuccessKeepsTransition() {
            var page=phone()
            compare(PhoneManager.opens,1)
            compare(PhoneManager.requestedSerial,"FAKE")
            compare(page.phase,"opening")
            verify(page.opening)
            page.startOpening();compare(PhoneManager.opens,1)
            PhoneManager.openFinished("OTHER",true);verify(page.opening)
            PhoneManager.openFinished("FAKE",true)
            compare(page.phase,"opening")
            verify(page.opened)
            tryCompare(stackView,"depth",1,2500)
            compare(PhoneManager.closes,0)
        }
        function test_cancelBeforePreparationCompletesIgnoresLateSuccess() {
            var page=phone()
            page.handleBack()
            compare(PhoneManager.closes,1)
            PhoneManager.openFinished("FAKE",true)
            compare(page.opened,false)
            tryCompare(stackView,"depth",1,1500)
            compare(PhoneManager.closes,1)
        }
        function test_launchDoesNotWaitForStackPushTransition() {
            var page=stackView.push("qrc:/gui/PhoneSegue.qml",{serial:"FAKE",computerName:"Phone"},StackView.PushTransition)
            verify(stackView.busy)
            compare(PhoneManager.opens,1)
            page.handleBack()
            tryCompare(stackView,"depth",1,1500)
            compare(PhoneManager.closes,1)
        }
        function test_removalBeforeTransitionCompletesClosesStartedProcess() {
            phone()
            PhoneManager.openFinished("FAKE",true)
            stackView.pop(null,StackView.Immediate)
            compare(PhoneManager.closes,1)
        }
        function test_cancelAfterFastSuccessClosesStartedProcess() {
            var page=phone()
            PhoneManager.openFinished("FAKE",true)
            page.handleBack()
            compare(PhoneManager.closes,1)
            tryCompare(stackView,"depth",1,1500)
            compare(PhoneManager.closes,1)
        }
        function test_synchronousFailureShowsErrorAndDoesNotRetry() {
            PhoneManager.acceptOpen=false;PhoneManager.lastError="Unavailable"
            var page=phone()
            compare(page.error,"Unavailable");compare(page.phase,"error")
            compare(page.opening,false)
            page.startOpening();compare(PhoneManager.opens,1)
        }
        function test_asynchronousFailureShowsErrorAndBackWorks() {
            var page=phone()
            PhoneManager.lastError="Preparation failed"
            PhoneManager.openFinished("FAKE",false)
            compare(page.error,"Preparation failed");compare(page.phase,"error")
            compare(page.opening,false)
            page.handleBack();tryCompare(stackView,"depth",1,1500)
            compare(PhoneManager.closes,0)
        }
        function test_earlyProcessFailureIsVisibleDuringAnimation() {
            var page=phone()
            PhoneManager.openFinished("FAKE",true)
            PhoneManager.lastError="Encoder failed"
            PhoneManager.streamFinished(1)
            compare(page.error,"Encoder failed");compare(page.phase,"error")
            compare(page.opened,false)
        }
        function test_reducedMotionCompletesWithoutExtraDelay() {
            SystemProperties.reducedMotion=true
            var page=phone()
            compare(PhoneManager.opens,1)
            PhoneManager.openFinished("FAKE",true)
            tryCompare(stackView,"depth",1,500)
            compare(PhoneManager.closes,0)
        }
    }
}
