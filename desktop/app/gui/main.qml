import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import QtQuick.Controls.Material
import QtCore

import ComputerManager 1.0
import AutoUpdateChecker 1.0
import StreamingPreferences 1.0
import SystemProperties 1.0
import SdlGamepadKeyNavigation 1.0
import PortaTheme 1.0

ApplicationWindow {
    property bool pollingActive: false

    // Set by SettingsView to force the back operation to pop all
    // pages except the initial view. This is required when doing
    // a retranslate() because AppView breaks for some reason.
    property bool clearOnBack: false

    id: window
    title: "Porta"
    width: 1280
    height: 800
    minimumWidth: 480
    minimumHeight: 560
    color: Porta.background

    // Porta follows the system light/dark scheme.
    Material.theme: Porta.dark ? Material.Dark : Material.Light
    Material.accent: Porta.primary
    Material.primary: Porta.primary
    Material.background: Porta.background
    Material.foreground: Porta.surfaceText
    font.family: Porta.fontFamily
    font.pixelSize: 14

    // Remember the last window size (windowed only).
    Settings {
        id: windowSettings
        category: "window"
        property int width: 1280
        property int height: 800
    }
    onWidthChanged: if (visibility === Window.Windowed && visible) windowSettings.width = width
    onHeightChanged: if (visibility === Window.Windowed && visible) windowSettings.height = height

    // This function runs prior to creation of the initial StackView item
    function doEarlyInit() {
        SdlGamepadKeyNavigation.enable()
    }

    Component.onCompleted: {
        width = Math.max(minimumWidth, windowSettings.width)
        height = Math.max(minimumHeight, windowSettings.height)

        // Show the window according to the user's preferences
        if (SystemProperties.hasDesktopEnvironment) {
            if (StreamingPreferences.uiDisplayMode == StreamingPreferences.UI_MAXIMIZED) {
                window.showMaximized()
            }
            else if (StreamingPreferences.uiDisplayMode == StreamingPreferences.UI_FULLSCREEN) {
                window.showFullScreen()
            }
            else {
                window.show()
            }
        } else {
            window.showFullScreen()
        }

        if (isGuiLaunch) {
            // Display any modal dialogs for configuration warnings
            if (StreamingPreferences.configurationWarnings) {
                if (SystemProperties.isWow64) {
                    wow64Dialog.open()
                }

                // Hardware acceleration and unmapped gamepads are checked asynchronously
                SystemProperties.hasHardwareAccelerationChanged.connect(hasHardwareAccelerationChanged)
                SystemProperties.unmappedGamepadsChanged.connect(hasUnmappedGamepadsChanged)
            }

            // We still need to load the remaining properties even if config warnings are disabled,
            // since some of them are used by the SettingsView to enable/disable certain options.
            SystemProperties.startAsyncLoad()
        }
    }

    function hasHardwareAccelerationChanged() {
        if (!SystemProperties.hasHardwareAcceleration && StreamingPreferences.videoDecoderSelection !== StreamingPreferences.VDS_FORCE_SOFTWARE) {
            noHwDecoderDialog.open()
        }
    }

    function hasUnmappedGamepadsChanged() {
        if (SystemProperties.unmappedGamepads) {
            unmappedGamepadDialog.unmappedGamepads = SystemProperties.unmappedGamepads
            unmappedGamepadDialog.open()
        }
    }

    // It would be better to use TextMetrics here, but it always lays out
    // the text slightly more compactly than real Text does in ToolTip,
    // causing unexpected line breaks to be inserted
    Text {
        id: tooltipTextLayoutHelper
        visible: false
        font: ToolTip.toolTip.font
        text: ToolTip.toolTip.text

        // Shared tooltip: 12/16 Inter with a capped width.
        ToolTip.toolTip.contentWidth: Math.min(tooltipTextLayoutHelper.width, 400)
        ToolTip.toolTip.font.family: Porta.fontFamily
        ToolTip.toolTip.font.pixelSize: 12
    }

    function goBack() {
        if (stackView.depth <= 1) {
            return
        }
        if (stackView.currentItem && stackView.currentItem.handleBack) {
            stackView.currentItem.handleBack()
            return
        }
        if (clearOnBack) {
            // Pop all items except the first one
            stackView.pop(null)
            clearOnBack = false
        }
        else {
            stackView.pop()
        }
    }

    function homeView() {
        return stackView.get(0)
    }

    function openAddDialog() {
        if (stackView.depth === 1 && stackView.currentItem instanceof PcView) {
            addPcDialog.open()
        }
    }

    function showSnackbar(text, actionText, actionFn) {
        snackbar.show(text, actionText, actionFn)
    }

    function openSettings() {
        navigateTo("qrc:/gui/SettingsView.qml", SettingsView)
    }

    // Closing the window while pairing or connecting cancels first.
    onClosing: (close) => {
        if (stackView.currentItem && stackView.currentItem.cancelAndQuit) {
            if (stackView.currentItem.cancelAndQuit()) {
                close.accepted = false
            }
        }
    }

    // Page change: 150 ms fade plus a 16 px slide.
    StackView {
        id: stackView
        anchors.fill: parent
        focus: true

        pushEnter: Transition {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Porta.pageDuration; easing.type: Easing.OutCubic }
            NumberAnimation { property: "x"; from: 16; to: 0; duration: Porta.pageDuration; easing.type: Easing.OutCubic }
        }
        pushExit: Transition {
            NumberAnimation { property: "opacity"; from: 1; to: 0; duration: Porta.pageDuration; easing.type: Easing.OutCubic }
        }
        popEnter: Transition {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Porta.pageDuration; easing.type: Easing.OutCubic }
            NumberAnimation { property: "x"; from: -16; to: 0; duration: Porta.pageDuration; easing.type: Easing.OutCubic }
        }
        popExit: Transition {
            NumberAnimation { property: "opacity"; from: 1; to: 0; duration: Porta.pageDuration; easing.type: Easing.OutCubic }
        }
        replaceEnter: pushEnter
        replaceExit: pushExit

        Component.onCompleted: {
            // Perform our early initialization before constructing
            // the initial view and pushing it to the StackView
            doEarlyInit()
            push(initialView)
        }

        onCurrentItemChanged: {
            // Ensure focus travels to the next view when going back
            if (currentItem) {
                currentItem.forceActiveFocus()
            }
        }

        // Esc at Home does nothing (no quit confirmation).
        Keys.onEscapePressed: goBack()
        Keys.onBackPressed: goBack()
        Keys.onMenuPressed: openSettings()

        // This is a keypress we've reserved for letting the
        // SdlGamepadKeyNavigation object tell us to show settings
        // when Menu is consumed by a focused control.
        Keys.onHangupPressed: openSettings()
    }

    Shortcut {
        sequences: [StandardKey.New]
        onActivated: window.openAddDialog()
    }
    Shortcut {
        sequence: "Ctrl+,"
        enabled: !(stackView.currentItem && stackView.currentItem.hideHeader)
        onActivated: window.openSettings()
    }
    Shortcut {
        sequences: [StandardKey.Quit]
        onActivated: window.close()
    }
    Shortcut {
        sequence: "Alt+Left"
        onActivated: goBack()
    }

    // This timer keeps us polling for 5 minutes of inactivity
    // to allow the user to work with Porta on a second display
    // while dealing with configuration issues. This will ensure
    // machines come online even if the input focus isn't on Porta.
    Timer {
        id: inactivityTimer
        interval: 5 * 60000
        onTriggered: {
            if (!active && pollingActive) {
                ComputerManager.stopPollingAsync()
                pollingActive = false
            }
        }
    }

    onVisibleChanged: {
        // Polling is only managed from the window for a normal GUI launch;
        // CLI commands (stream/quit/pair) manage it via the ComputerSeeker.
        if (isGuiLaunch) {
            // When we become invisible while streaming is going on,
            // stop polling immediately.
            if (!visible) {
                inactivityTimer.stop()

                if (pollingActive) {
                    ComputerManager.stopPollingAsync()
                    pollingActive = false
                }
            }
            else if (active) {
                // When we become visible and active again, start polling
                inactivityTimer.stop()

                // Restart polling if it was stopped
                if (!pollingActive) {
                    ComputerManager.startPolling()
                    pollingActive = true
                }
            }
        }

        // Poll for gamepad input only when the window is in focus
        SdlGamepadKeyNavigation.notifyWindowFocus(visible && active)
    }

    onActiveChanged: {
        // Polling is only managed from the window for a normal GUI launch;
        // CLI commands (stream/quit/pair) manage it via the ComputerSeeker.
        if (isGuiLaunch) {
            if (active) {
                // Stop the inactivity timer
                inactivityTimer.stop()

                // Restart polling if it was stopped
                if (!pollingActive) {
                    ComputerManager.startPolling()
                    pollingActive = true
                }
            }
            else {
                // Start the inactivity timer to stop polling
                // if focus does not return within a few minutes.
                inactivityTimer.restart()
            }
        }

        // Poll for gamepad input only when the window is in focus
        SdlGamepadKeyNavigation.notifyWindowFocus(visible && active)
    }

    function navigateTo(url, objectType)
    {
        var existingItem = stackView.find(function(item, index) {
            return item instanceof objectType
        })

        if (existingItem !== null) {
            // Pop to the existing item
            stackView.pop(existingItem)
        }
        else {
            // Create a new item
            stackView.push(url)
        }
    }

    // Porta header: 64 px, same centered column as the content. Home shows the
    // brand and Settings; sub-pages show back plus the page title. Pages with
    // hideHeader (pairing, connecting) have no header.
    header: Item {
        id: toolBar

        readonly property var page: stackView.currentItem
        readonly property bool isHome: stackView.depth <= 1
        readonly property bool firstRun: isHome && page && page.firstRun === true
        readonly property int gutter: Porta.gutter(window.width)
        readonly property int columnWidth: Math.min(Porta.contentMaxWidth, window.width - 2 * gutter)

        height: visible ? 64 : 0
        visible: !(page && page.hideHeader === true)

        Rectangle {
            anchors.fill: parent
            color: Porta.surfaceContainer
            opacity: toolBar.page && toolBar.page.scrolled === true ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: Porta.fadeDuration } }
        }

        Item {
            id: column
            width: toolBar.columnWidth
            height: parent.height
            anchors.horizontalCenter: parent.horizontalCenter

            // Home: logo and wordmark
            Row {
                anchors.verticalCenter: parent.verticalCenter
                spacing: 10
                visible: toolBar.isHome && !toolBar.firstRun

                Image {
                    width: 30
                    height: 30
                    anchors.verticalCenter: parent.verticalCenter
                    source: Porta.dark ? "qrc:/res/porta/logo_dark.png" : "qrc:/res/porta/logo_light.png"
                    sourceSize.width: 256
                    sourceSize.height: 256
                    mipmap: true
                    smooth: true
                    Accessible.ignored: true
                }
                PortaWordmark {
                    width: 72
                    height: 26
                    anchors.verticalCenter: parent.verticalCenter
                }
            }

            // Sub-pages: back and title
            RowLayout {
                anchors.left: parent.left
                anchors.leftMargin: -8
                anchors.right: settingsButton.left
                anchors.verticalCenter: parent.verticalCenter
                spacing: 4
                visible: !toolBar.isHome

                PortaIconButton {
                    id: backButton
                    iconName: "back"
                    tip: qsTr("Back")
                    onClicked: goBack()
                }
                PText {
                    Layout.fillWidth: true
                    text: toolBar.page ? toolBar.page.objectName : ""
                    size: 22
                    lineHeightPx: 28
                    weight: 500
                    elide: Text.ElideRight
                    Accessible.role: Accessible.Heading
                }
            }

            PortaIconButton {
                id: settingsButton
                anchors.right: parent.right
                anchors.rightMargin: -8
                anchors.verticalCenter: parent.verticalCenter
                visible: toolBar.isHome
                iconName: "settings"
                tip: qsTr("Settings") + " (Ctrl+,)"
                onClicked: window.openSettings()
                Keys.onDownPressed: stackView.currentItem.forceActiveFocus(Qt.TabFocus)
            }
        }
    }

    AddPcDialog {
        id: addPcDialog
        onHostAdded: function(uuid) {
            // An unpaired new PC goes straight to the PIN page.
            var home = window.homeView()
            if (home && home.pairNewHost) {
                home.pairNewHost(uuid)
            }
        }
    }

    PortaSnackbar {
        id: snackbar
    }

    ErrorMessageDialog {
        id: noHwDecoderDialog
        text: qsTr("No functioning hardware accelerated video decoder was detected by Porta. " +
                   "Your streaming performance may be severely degraded in this configuration.")
        helpText: qsTr("Click the Help button for more information on solving this problem.")
        helpUrl: "https://github.com/moonlight-stream/moonlight-docs/wiki/Fixing-Hardware-Decoding-Problems"
    }

    NavigableMessageDialog {
        id: wow64Dialog
        standardButtons: Dialog.Ok | Dialog.Cancel
        text: qsTr("This version of Porta isn't optimized for your PC. Please download the '%1' version of Porta for the best streaming performance.").arg(SystemProperties.friendlyNativeArchName)
        onAccepted: {
            Qt.openUrlExternally("https://github.com/moonlight-stream/moonlight-qt/releases");
        }
    }

    ErrorMessageDialog {
        id: unmappedGamepadDialog
        property string unmappedGamepads : ""
        text: qsTr("Porta detected gamepads without a mapping:") + "\n" + unmappedGamepads
        helpTextSeparator: "\n\n"
        helpText: qsTr("Click the Help button for information on how to map your gamepads.")
        helpUrl: "https://github.com/moonlight-stream/moonlight-docs/wiki/Gamepad-Mapping"
    }

    // HACK: This belongs in StreamSegue but keeping a dialog around after the parent
    // dies can trigger bugs in Qt 5.12 that cause the app to crash. For now, we will
    // host this dialog in a QML component that is never destroyed.
    //
    // Porta shows GUI launch errors in place; this remains for command-line launches.
    ErrorMessageDialog {
        id: streamSegueErrorDialog

        property bool quitAfter: false

        onClosed: {
            if (quitAfter) {
                Qt.quit()
            }

            // StreamSegue assumes its dialog will be re-created each time we
            // start streaming, so fake it by wiping out the text each time.
            text = ""
        }
    }
}
