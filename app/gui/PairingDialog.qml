import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PortaTheme 1.0

FocusScope {
    id:dialog
    property string computerName:""
    property bool enterCode:false
    property string pin:""
    property string error:""
    property bool busy:false
    property bool cancellable:true
    property string busyMessage:""
    property bool confirmLeaving:false
    property var previousFocus:null
    signal cancelRequested()
    signal submitted(string code)
    function reset(){input.text="";error="";confirmLeaving=false}
    function cancel(){if(!cancellable)return;if(enterCode && input.text!=="" && !confirmLeaving)confirmLeaving=true;else cancelRequested()}
    function focusControl(){if(enterCode&&!confirmLeaving&&!busy)input.forceActiveFocus();else if(cancellable)cancelButton.forceActiveFocus();else popup.forceActiveFocus()}
    onActiveFocusChanged:if(activeFocus&&popup.visible)focusControl()
    onConfirmLeavingChanged:if(popup.visible)focusControl()
    onBusyChanged:if(popup.visible)focusControl()
    onEnterCodeChanged:if(popup.visible)Qt.callLater(focusControl)
    Popup {
        id:popup
        width:dialog.width;height:dialog.height;padding:0
        modal:true;focus:true;visible:dialog.visible;closePolicy:Popup.NoAutoClose
        Overlay.modal:Item {}
        background:Rectangle {color:Porta.scrim}
        onAboutToShow:dialog.previousFocus=dialog.Window.window?dialog.Window.window.activeFocusItem:null
        onOpened:dialog.focusControl()
        onClosed:{input.focus=false;if(dialog.previousFocus&&dialog.previousFocus.visible&&dialog.previousFocus.enabled)dialog.previousFocus.forceActiveFocus()}
        contentItem:Item {
        Keys.onEscapePressed:dialog.cancel()
        MouseArea {anchors.fill:parent;onClicked:dialog.cancel()}
    Rectangle {
        width:Math.min(460,dialog.width-32);height:contents.implicitHeight+(dialog.width<=720?46:54);anchors.centerIn:parent
        radius:dialog.width<=720?22:26;color:Porta.tile;border.width:1;border.color:Porta.edge2
        objectName:"pairingCard"
        MouseArea {anchors.fill:parent}
        PortaIconButton {z:2;anchors.top:parent.top;anchors.right:parent.right;anchors.margins:14;width:34;height:34;iconName:"close";enabled:dialog.cancellable;tip:qsTr("Close");onClicked:dialog.cancel()}
        ColumnLayout {
            id:contents;x:dialog.width<=720?20:28;y:dialog.width<=720?26:30;width:parent.width-2*x;spacing:0
            SmallDoor {Layout.alignment:Qt.AlignHCenter;Layout.preferredWidth:46;Layout.preferredHeight:62;mode:dialog.enterCode?"lit":"linking"}
            PText {Layout.fillWidth:true;Layout.topMargin:16;text:dialog.confirmLeaving?qsTr("Leave pairing?"):dialog.enterCode?qsTr("%1 wants to pair").arg(dialog.computerName):qsTr("Pair %1").arg(dialog.computerName);size:25;lineHeightPx:29;weight:640;font.letterSpacing:-0.75;horizontalAlignment:Text.AlignHCenter;wrapMode:Text.Wrap}
            PText {Layout.fillWidth:true;Layout.topMargin:8;text:!dialog.cancellable?dialog.busyMessage:dialog.confirmLeaving?qsTr("%1 will not be paired. You can request another code whenever you want.").arg(dialog.computerName):dialog.enterCode?qsTr("Enter the code shown on %1.").arg(dialog.computerName):qsTr("On %1, open Porta and enter this code.").arg(dialog.computerName);color:Porta.ink2;size:15;lineHeightPx:22;horizontalAlignment:Text.AlignHCenter;wrapMode:Text.Wrap}
            Item {
                Layout.fillWidth:true;Layout.preferredHeight:78;Layout.topMargin:22;visible:!dialog.confirmLeaving
                Row {
                    anchors.horizontalCenter:parent.horizontalCenter;spacing:10
                    Repeater {
                        model:4
                        Rectangle {
                            required property int index
                            readonly property string digit:dialog.enterCode?input.text.charAt(index):dialog.pin.charAt(index)
                            width:dialog.width<=720?56:60;height:dialog.width<=720?74:78
                            topLeftRadius:30;topRightRadius:30;bottomLeftRadius:10;bottomRightRadius:10
                            color:digit!==""?Porta.alpha(Porta.acc,0.12):Porta.tile2
                            border.width:dialog.error!==""||digit!==""?1.5:1
                            border.color:dialog.error!==""?Porta.attn:digit!==""?Porta.alpha(Porta.acc,0.6):Porta.edge2
                            PText {anchors.centerIn:parent;anchors.verticalCenterOffset:8;text:parent.digit;size:dialog.width<=720?34:38;weight:620;font.features:({"tnum":1,"cv11":1,"ss03":1})}
                            Rectangle {visible:dialog.enterCode&&input.activeFocus&&index===input.text.length;width:2;height:34;anchors.centerIn:parent;color:Porta.acc;SequentialAnimation on opacity {running:parent.visible&&!Porta.reducedMotion;loops:Animation.Infinite;NumberAnimation{to:0;duration:500} NumberAnimation{to:1;duration:500}}}
                        }
                    }
                }
                TextInput {
                    id:input;anchors.fill:parent;visible:dialog.enterCode;opacity:0.01;color:"transparent";cursorVisible:false
                    maximumLength:4;inputMethodHints:Qt.ImhDigitsOnly;validator:RegularExpressionValidator{regularExpression:/[0-9]{0,4}/}
                    enabled:!dialog.busy&&!dialog.confirmLeaving;activeFocusOnTab:dialog.enterCode&&!dialog.confirmLeaving;objectName:"pairingCodeInput"
                    Accessible.name:qsTr("4-digit code")
                    Keys.onReturnPressed:if(text.length===4&&!dialog.busy)dialog.submitted(text)
                    onTextChanged:dialog.error=""
                }
            }
            PText {Layout.fillWidth:true;Layout.topMargin:8;Layout.minimumHeight:22;visible:dialog.enterCode&&!dialog.confirmLeaving;text:dialog.error;color:Porta.attnInk;size:13.5;weight:500;horizontalAlignment:Text.AlignHCenter;wrapMode:Text.Wrap;Accessible.role:Accessible.AlertMessage}
            RowLayout {
                visible:!dialog.enterCode&&!dialog.confirmLeaving;Layout.alignment:Qt.AlignHCenter;Layout.topMargin:20;spacing:8
                PortaSpinner {size:14;visible:dialog.error===""}
                PText {text:dialog.error!==""?dialog.error:qsTr("Waiting for %1…").arg(dialog.computerName);color:dialog.error!==""?Porta.attnInk:Porta.ink2;wrapMode:Text.Wrap}
            }
            RowLayout {
                Layout.fillWidth:true;Layout.topMargin:24;spacing:10
                PortaButton {id:cancelButton;Layout.fillWidth:true;objectName:"cancelPairing";enabled:dialog.cancellable;kind:"ghost";text:dialog.confirmLeaving?qsTr("Keep writing"):qsTr("Cancel");onClicked:dialog.confirmLeaving?dialog.confirmLeaving=false:dialog.cancel()}
                PortaButton {Layout.fillWidth:true;visible:dialog.enterCode||dialog.confirmLeaving;objectName:"submitPairing";kind:dialog.confirmLeaving?"solid":"go";text:dialog.confirmLeaving?qsTr("Leave"):qsTr("Pair");enabled:dialog.cancellable&&(dialog.confirmLeaving||(input.text.length===4&&!dialog.busy));onClicked:dialog.confirmLeaving?dialog.cancel():dialog.submitted(input.text)}
            }
        }
    }
        }
    }
}
