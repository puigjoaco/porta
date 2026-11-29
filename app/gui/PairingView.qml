import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import ComputerManager 1.0
import ComputerModel 1.0
import StreamingPreferences 1.0
import PortaTheme 1.0

// PIN page (replaces the upstream pairing message box). After pairing,
// Porta returns to the list; it never connects on its own.
FocusScope {
    id: page

    property int computerIndex
    property string computerName
    property string computerUuid
    property ComputerModel computerModel

    // "waiting", "paired", "failed"
    property string state_: "waiting"
    property string pin: ""
    property string failureReason: ""
    property bool abandoned: false
    property int litDigits: 0

    readonly property bool hideHeader: true
    objectName: qsTr("Pair")

    function startPairing() {
        state_ = "waiting"
        failureReason = ""
        litDigits = 0
        pin = computerModel.generatePinString()
        computerModel.pairComputer(computerIndex, pin)
    }

    function leave() {
        // Any late result is ignored; see the report for the upstream FIXME.
        abandoned = true
        stackView.pop()
    }

    // Esc, back and the window's close button cancel.
    function handleBack() { leave() }

    function handleResult(uuid, result) {
        if (abandoned || uuid !== computerUuid || state_ !== "waiting") {
            return
        }
        if (result === ComputerManager.PR_PAIRED) {
            state_ = "paired"
            StreamingPreferences.hasPaired = true
            StreamingPreferences.save()
            lightTimer.start()
        }
        else {
            state_ = "failed"
            failureReason = result === ComputerManager.PR_PIN_WRONG ? qsTr("The PIN doesn't match.")
                          : result === ComputerManager.PR_BUSY ? qsTr("%1 is pairing another device.").arg(computerName)
                          : ""
            retryButton.forceActiveFocus()
        }
    }

    Component.onCompleted: computerModel.pairingResult.connect(handleResult)
    Component.onDestruction: computerModel.pairingResult.disconnect(handleResult)

    property bool started: false
    StackView.onActivated: {
        if (!started) {
            started = true
            startPairing()
        }
        page.forceActiveFocus()
    }

    Keys.onEscapePressed: leave()
    Keys.onBackPressed: leave()

    // The digits turn primary_container one after another, then Porta
    // returns to the list.
    Timer {
        id: lightTimer
        interval: Porta.reducedMotion ? 1 : 40
        repeat: true
        onTriggered: {
            page.litDigits++
            if (page.litDigits >= 4) {
                stop()
                doneTimer.start()
            }
        }
    }
    Timer {
        id: doneTimer
        interval: Porta.reducedMotion ? 150 : 600
        onTriggered: {
            if (!page.abandoned && stackView.currentItem === page) {
                page.abandoned = true
                stackView.pop(null)
            }
        }
    }

    Rectangle {
        anchors.fill: parent
        color: Porta.background
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Item { Layout.preferredHeight: 56 }

        // Arch with halo
        Item {
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: 192
            Layout.preferredHeight: 192

            PortaHalo {
                anchors.fill: parent
            }
            Image {
                anchors.centerIn: parent
                width: 64
                height: 88
                source: "qrc:/res/porta/arch.svg"
                sourceSize.width: 128
                sourceSize.height: 176
            }
            Canvas {
                // Light core at the base of the arch once paired.
                x: 56
                y: 120
                width: 80
                height: 40
                visible: page.state_ === "paired"
                onPaint: {
                    var ctx = getContext("2d")
                    ctx.reset()
                    ctx.save()
                    ctx.translate(40, 20)
                    ctx.scale(1, 0.5)
                    var g = ctx.createRadialGradient(0, 0, 0, 0, 0, 40)
                    g.addColorStop(0, "rgba(255,251,242,0.95)")
                    g.addColorStop(0.45, "rgba(255,231,194,0.55)")
                    g.addColorStop(1, "rgba(255,217,166,0)")
                    ctx.fillStyle = g
                    ctx.beginPath()
                    ctx.arc(0, 0, 40, 0, Math.PI * 2)
                    ctx.fill()
                    ctx.restore()
                }
            }
        }

        PText {
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: 8
            Layout.maximumWidth: Math.min(560, page.width - 48)
            text: page.state_ === "failed" ? qsTr("Couldn't pair") : qsTr("Enter this PIN on %1").arg(page.computerName)
            size: 24
            lineHeightPx: 32
            weight: 600
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            Accessible.role: Accessible.Heading
        }

        PText {
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: 8
            Layout.maximumWidth: Math.min(480, page.width - 48)
            visible: page.state_ === "waiting"
            text: qsTr("On %1, open the pairing request notification and enter the PIN there.").arg(page.computerName)
            color: Porta.surfaceTextVariant
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
        }

        Row {
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: 32
            spacing: 10
            Accessible.role: Accessible.StaticText
            Accessible.name: page.pin.split("").join(" ")

            Repeater {
                model: 4
                delegate: Rectangle {
                    required property int index
                    readonly property bool lit: page.state_ === "paired" && index < page.litDigits
                    width: 60
                    height: 76
                    radius: Porta.radiusDigit
                    color: lit ? Porta.primaryContainer : Porta.surfaceContainerHigh
                    Behavior on color { ColorAnimation { duration: Porta.reducedMotion ? 0 : 120 } }

                    PText {
                        anchors.centerIn: parent
                        text: page.pin.charAt(index)
                        size: 36
                        lineHeightPx: 44
                        weight: 600
                        font.letterSpacing: 0.72
                        font.features: { "tnum": 1 }
                        color: page.state_ === "failed" ? Porta.error
                             : (parent.lit ? Porta.primaryContainerContent : Porta.surfaceText)
                    }
                }
            }
        }

        // Waiting / paired status
        Row {
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: 32
            Layout.preferredHeight: 32
            spacing: 8
            visible: page.state_ !== "failed"

            PortaSpinner {
                visible: page.state_ === "waiting"
                size: 20
                anchors.verticalCenter: parent.verticalCenter
            }
            PIcon {
                visible: page.state_ === "paired"
                glyph: "check"
                size: 20
                color: Porta.primary
                anchors.verticalCenter: parent.verticalCenter
            }
            PText {
                anchors.verticalCenter: parent.verticalCenter
                text: page.state_ === "paired" ? qsTr("Paired") : qsTr("Waiting")
                color: page.state_ === "paired" ? Porta.primary : Porta.surfaceTextVariant
            }
        }

        // Failure
        PText {
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: 24
            visible: page.state_ === "failed" && page.failureReason !== ""
            text: page.failureReason
            color: Porta.surfaceTextVariant
            horizontalAlignment: Text.AlignHCenter
        }
        PortaButton {
            id: retryButton
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: 24
            visible: page.state_ === "failed"
            kind: "filled"
            size: "large"
            text: qsTr("Retry")
            onClicked: page.startPairing()
        }

        Item { Layout.fillHeight: true }

        PortaButton {
            Layout.alignment: Qt.AlignHCenter
            Layout.bottomMargin: 32
            kind: "text"
            text: qsTr("Cancel")
            onClicked: page.leave()
        }
    }
}
