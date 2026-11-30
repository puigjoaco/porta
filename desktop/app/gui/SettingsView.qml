import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import StreamingPreferences 1.0
import ComputerManager 1.0
import SystemProperties 1.0
import SdlGamepadKeyNavigation 1.0
import PortaTheme 1.0

// Settings. Changes save immediately and apply to the next connection.
// Defaults are tuned for low latency on a local network.
Flickable {
    id: settingsPage
    objectName: qsTr("Settings")

    readonly property bool scrolled: contentY > 1
    property bool advancedOpen: false

    readonly property int gutter: Porta.gutter(width)
    readonly property int columnWidth: Math.min(Porta.contentMaxWidth, width - 2 * gutter)

    contentWidth: width
    contentHeight: column.implicitHeight + 8
    boundsBehavior: Flickable.StopAtBounds
    clip: true
    focus: true
    activeFocusOnTab: true

    ScrollBar.vertical: ScrollBar {}

    function ensureFocusVisible() {
        var item = window.activeFocusItem
        if (!item) return
        var ancestor = item
        while (ancestor && ancestor !== column) ancestor = ancestor.parent
        if (!ancestor) return
        var rect = item.mapToItem(settingsPage.contentItem, 0, 0)
        if (rect.y < contentY) contentY = Math.max(0, rect.y - 8)
        else if (rect.y + item.height > contentY + height)
            contentY = Math.min(Math.max(0, contentHeight - height), rect.y + item.height - height + 8)
    }
    Connections {
        target: window
        function onActiveFocusItemChanged() { settingsPage.ensureFocusVisible() }
    }

    StackView.onActivated: {
        SdlGamepadKeyNavigation.setUiNavMode(true)
    }
    StackView.onDeactivating: {
        SdlGamepadKeyNavigation.setUiNavMode(false)
        StreamingPreferences.save()
    }
    Component.onDestruction: {
        // Also save preferences on destruction, since we won't get a
        // deactivating callback if the user just closes Porta
        StreamingPreferences.save()
    }

    function save() {
        StreamingPreferences.save()
    }

    function applyRecommendedBitrate() {
        if (StreamingPreferences.autoAdjustBitrate) {
            StreamingPreferences.bitrateKbps = StreamingPreferences.recommendedBitrate(
                        StreamingPreferences.width, StreamingPreferences.height,
                        StreamingPreferences.fps, StreamingPreferences.enableYUV444)
        }
    }

    // Everything "Restablecer" can change, for "Deshacer".
    readonly property var resettable: [
        "width", "height", "fps", "bitrateKbps", "unlockBitrate", "autoAdjustBitrate",
        "autoResolution", "autoFps", "enableVsync", "gameOptimizations", "playAudioOnHost", "microphone", "camera", "cameraDevice",
        "multiController", "enableMdns", "quitAppAfter", "absoluteMouseMode", "absoluteTouchMode",
        "framePacing", "connectionWarnings", "showPerformanceOverlay", "audioConfig",
        "videoCodecConfig", "enableHdr", "enableYUV444", "videoDecoderSelection",
        "rendererSelection", "windowMode", "muteOnFocusLoss", "keepAwake",
        "captureSysKeysMode", "language", "desktopGestures"
    ]

    // Discovery reads enableMdns only when polling starts.
    function restartDiscoveryIfChanged(before) {
        if (StreamingPreferences.enableMdns !== before && window.pollingActive) {
            ComputerManager.stopPollingAsync()
            ComputerManager.startPolling()
        }
    }

    function resetToRecommended() {
        var snapshot = {}
        for (var i = 0; i < resettable.length; i++) {
            snapshot[resettable[i]] = StreamingPreferences[resettable[i]]
        }
        var oldLanguage = StreamingPreferences.language
        StreamingPreferences.resetToDefaults()
        if (StreamingPreferences.language !== oldLanguage) {
            StreamingPreferences.retranslate()
        }
        restartDiscoveryIfChanged(snapshot.enableMdns)
        window.showSnackbar(qsTr("Settings reset"), qsTr("Undo"), function() {
            var languageBeforeUndo = StreamingPreferences.language
            var mdnsBeforeUndo = StreamingPreferences.enableMdns
            for (var key in snapshot) {
                StreamingPreferences[key] = snapshot[key]
            }
            StreamingPreferences.save()
            if (StreamingPreferences.language !== languageBeforeUndo) {
                StreamingPreferences.retranslate()
            }
            settingsPage.restartDiscoveryIfChanged(mdnsBeforeUndo)
        })
    }

    ColumnLayout {
        id: column
        x: Math.round((settingsPage.width - settingsPage.columnWidth) / 2)
        width: settingsPage.columnWidth
        spacing: 2

        // ---- General ----------------------------------------------------
        SectionLabel { text: qsTr("General"); first: true }

        SettingsRow {
            label: qsTr("When Porta opens")
            first: true
            last: true

            PortaSelect {
                readonly property var paired: {
                    var home = window.homeView()
                    return home && home.pairedComputers ? home.pairedComputers() : []
                }
                options: {
                    var list = [{ "text": qsTr("Show my computers"), "value": "" }]
                    for (var i = 0; i < paired.length; i++) {
                        list.push({ "text": qsTr("Connect to %1").arg(paired[i].name), "value": paired[i].uuid })
                    }
                    return list
                }
                currentValue: StreamingPreferences.startupHost
                onActivated: (value) => {
                    StreamingPreferences.startupHost = value
                    settingsPage.save()
                }
            }
        }

        // ---- Imagen -----------------------------------------------------
        SectionLabel { text: qsTr("Picture") }

        SettingsRow {
            label: qsTr("Resolution")
            first: true

            PortaSelect {
                readonly property size nativeSize: StreamingPreferences.nativeResolution()
                options: {
                    var list = [{ "text": qsTr("Automatic (%1 × %2)").arg(nativeSize.width).arg(nativeSize.height), "value": "auto" }]
                    var sizes = [[3840, 2160], [2560, 1600], [2560, 1440], [1920, 1200], [1920, 1080], [1280, 800], [1280, 720]]
                    var current = StreamingPreferences.width + "x" + StreamingPreferences.height
                    var found = false
                    for (var i = 0; i < sizes.length; i++) {
                        var key = sizes[i][0] + "x" + sizes[i][1]
                        found = found || key === current
                        list.push({ "text": sizes[i][0] + " × " + sizes[i][1], "value": key })
                    }
                    if (!StreamingPreferences.autoResolution && !found) {
                        list.push({ "text": StreamingPreferences.width + " × " + StreamingPreferences.height, "value": current })
                    }
                    return list
                }
                currentValue: StreamingPreferences.autoResolution ? "auto" : StreamingPreferences.width + "x" + StreamingPreferences.height
                onActivated: (value) => {
                    if (value === "auto") {
                        StreamingPreferences.autoResolution = true
                        StreamingPreferences.width = nativeSize.width
                        StreamingPreferences.height = nativeSize.height
                    }
                    else {
                        var parts = value.split("x")
                        StreamingPreferences.autoResolution = false
                        StreamingPreferences.width = parseInt(parts[0])
                        StreamingPreferences.height = parseInt(parts[1])
                    }
                    settingsPage.applyRecommendedBitrate()
                    settingsPage.save()
                }
            }
        }

        SettingsRow {
            label: qsTr("Frames per second")

            PortaSelect {
                readonly property int nativeFps: StreamingPreferences.nativeRefreshRate()
                options: {
                    var list = [{ "text": qsTr("Automatic (%1)").arg(nativeFps), "value": 0 }]
                    var rates = [144, 120, 90, 60, 30]
                    if (!StreamingPreferences.autoFps && rates.indexOf(StreamingPreferences.fps) < 0) {
                        rates.push(StreamingPreferences.fps)
                    }
                    for (var i = 0; i < rates.length; i++) {
                        list.push({ "text": "" + rates[i], "value": rates[i] })
                    }
                    return list
                }
                currentValue: StreamingPreferences.autoFps ? 0 : StreamingPreferences.fps
                onActivated: (value) => {
                    StreamingPreferences.autoFps = value === 0
                    StreamingPreferences.fps = value === 0 ? nativeFps : value
                    settingsPage.applyRecommendedBitrate()
                    settingsPage.save()
                }
            }
        }

        // Quality: slider with the value at the right; when it differs from
        // the recommendation, a marker and an "Automatic" reset appear.
        Item {
            id: qualityRow
            Layout.fillWidth: true
            implicitHeight: 80

            readonly property int recommended: StreamingPreferences.recommendedBitrate(
                    StreamingPreferences.width, StreamingPreferences.height,
                    StreamingPreferences.fps, StreamingPreferences.enableYUV444)
            readonly property bool isAuto: StreamingPreferences.autoAdjustBitrate

            Rectangle {
                anchors.fill: parent
                color: Porta.surfaceContainer
                radius: Porta.radiusSmall
            }

            PText {
                x: 16
                y: 12
                text: qsTr("Quality")
                size: 16
                lineHeightPx: 24
            }

            Row {
                anchors.right: parent.right
                anchors.rightMargin: qualityRow.isAuto ? 16 : 8
                y: qualityRow.isAuto ? 12 : 6
                spacing: 8

                PText {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qualityRow.isAuto
                          ? qsTr("%1 Mbps").arg(Math.round(slider.value / 1000)) + " · " + qsTr("Automatic", "quality")
                          : qsTr("%1 Mbps").arg(Math.round(slider.value / 1000))
                    weight: 500
                    color: Porta.surfaceTextVariant
                    font.features: { "tnum": 1 }
                }
                PortaButton {
                    anchors.verticalCenter: parent.verticalCenter
                    visible: !qualityRow.isAuto
                    kind: "text"
                    size: "small"
                    text: qsTr("Automatic", "quality")
                    onClicked: {
                        StreamingPreferences.autoAdjustBitrate = true
                        StreamingPreferences.bitrateKbps = qualityRow.recommended
                        settingsPage.save()
                    }
                }
            }

            Slider {
                id: slider
                x: 16
                width: parent.width - 32
                y: 44
                height: 24
                from: 5000
                to: 150000
                stepSize: 1000
                snapMode: Slider.SnapAlways
                value: StreamingPreferences.bitrateKbps
                padding: 0
                Accessible.name: qsTr("Quality")

                onMoved: {
                    StreamingPreferences.autoAdjustBitrate = false
                    StreamingPreferences.bitrateKbps = value
                }
                onPressedChanged: if (!pressed) settingsPage.save()

                background: Item {
                    x: slider.leftPadding
                    y: slider.topPadding + slider.availableHeight / 2 - 2
                    width: slider.availableWidth
                    height: 4

                    Rectangle {
                        anchors.fill: parent
                        radius: 2
                        color: Porta.surfaceContainerHighest
                    }
                    Rectangle {
                        width: slider.visualPosition * parent.width
                        height: parent.height
                        radius: 2
                        color: Porta.primary
                    }
                    Rectangle {
                        // Recommended position
                        visible: !qualityRow.isAuto
                        width: 4
                        height: 4
                        radius: 2
                        x: (qualityRow.recommended - slider.from) / (slider.to - slider.from) * parent.width - 2
                        color: Porta.surfaceTextVariant
                    }
                }

                handle: Rectangle {
                    x: slider.leftPadding + slider.visualPosition * (slider.availableWidth) - width / 2
                    y: slider.topPadding + slider.availableHeight / 2 - height / 2
                    width: 20
                    height: 20
                    radius: 10
                    color: Porta.primary

                    Rectangle {
                        anchors.centerIn: parent
                        width: 40
                        height: 40
                        radius: 20
                        z: -1
                        color: Porta.primary
                        opacity: slider.pressed ? 0.12 : (slider.hovered ? 0.08 : 0)
                    }
                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: -4
                        radius: width / 2
                        color: "transparent"
                        border.width: 2
                        border.color: Porta.primary
                        visible: slider.visualFocus
                    }
                }
            }
        }

        SettingsRow {
            label: qsTr("Codec")
            last: true

            PortaSelect {
                options: [
                    { "text": qsTr("Automatic"), "value": StreamingPreferences.VCC_AUTO },
                    { "text": "H.264", "value": StreamingPreferences.VCC_FORCE_H264 },
                    { "text": "HEVC (H.265)", "value": StreamingPreferences.VCC_FORCE_HEVC },
                    { "text": "AV1", "value": StreamingPreferences.VCC_FORCE_AV1 }
                ]
                currentValue: StreamingPreferences.videoCodecConfig
                onActivated: (value) => { StreamingPreferences.videoCodecConfig = value; settingsPage.save() }
            }
        }

        // ---- Sonido -----------------------------------------------------
        SectionLabel { text: qsTr("Sound") }

        SettingsRow {
            label: qsTr("Play sound on")
            first: true
            last: Qt.platform.os !== "linux"

            PortaSelect {
                options: [
                    { "text": qsTr("This device"), "value": false },
                    { "text": qsTr("This device and the remote computer"), "value": true }
                ]
                currentValue: StreamingPreferences.playAudioOnHost
                onActivated: (value) => { StreamingPreferences.playAudioOnHost = value; settingsPage.save() }
            }
        }

        SettingsRow {
            label: qsTr("Microphone")
            description: qsTr("During a stream: Ctrl+Alt+Shift+B")
            visible: Qt.platform.os === "linux"

            PortaSwitch {
                objectName: "microphoneSwitch"
                checked: StreamingPreferences.microphone
                onToggled: { StreamingPreferences.microphone = checked; settingsPage.save() }
                Accessible.name: qsTr("Microphone")
            }
        }

        SettingsRow {
            label: qsTr("Camera")
            description: qsTr("During a stream: Ctrl+Alt+Shift+W")
            visible: Qt.platform.os === "linux"

            PortaSwitch {
                objectName: "cameraSwitch"
                checked: StreamingPreferences.camera
                onToggled: { StreamingPreferences.camera = checked; settingsPage.save() }
                Accessible.name: qsTr("Camera")
            }
        }

        SettingsRow {
            label: qsTr("Camera device")
            visible: Qt.platform.os === "linux"
            last: true

            PortaSelect {
                options: StreamingPreferences.cameraDevices()
                currentValue: StreamingPreferences.cameraDevice
                onClicked: options = StreamingPreferences.cameraDevices()
                onActivated: (value) => { StreamingPreferences.cameraDevice = value; settingsPage.save() }
                Accessible.name: qsTr("Camera device")
            }
        }

        // ---- Ratón y teclado ----------------------------------------------
        SectionLabel { text: qsTr("Mouse and keyboard") }

        SettingsRow {
            label: qsTr("Mouse")
            first: true

            PortaSelect {
                options: [
                    { "text": qsTr("Desktop"), "value": true },
                    { "text": qsTr("Games"), "value": false }
                ]
                currentValue: StreamingPreferences.absoluteMouseMode
                onActivated: (value) => { StreamingPreferences.absoluteMouseMode = value; settingsPage.save() }
            }
        }

        SettingsRow {
            label: qsTr("System shortcuts")
            description: qsTr("Alt+Tab, Super and similar")

            PortaSelect {
                options: [
                    { "text": qsTr("In full screen"), "value": StreamingPreferences.CSK_FULLSCREEN },
                    { "text": qsTr("Always"), "value": StreamingPreferences.CSK_ALWAYS },
                    { "text": qsTr("Never"), "value": StreamingPreferences.CSK_OFF }
                ]
                currentValue: StreamingPreferences.captureSysKeysMode
                onActivated: (value) => { StreamingPreferences.captureSysKeysMode = value; settingsPage.save() }
            }
        }

        SettingsRow {
            label: qsTr("Three-finger gestures")
            description: qsTr("Down minimizes, up returns")
            last: true

            PortaSwitch {
                checked: StreamingPreferences.desktopGestures
                onToggled: { StreamingPreferences.desktopGestures = checked; settingsPage.save() }
                Accessible.name: qsTr("Three-finger gestures")
            }
        }

        // ---- Avanzado (collapsed) -----------------------------------------
        ItemDelegate {
            id: advancedToggle
            Layout.fillWidth: true
            Layout.topMargin: 24
            implicitHeight: 56
            hoverEnabled: true
            padding: 0
            verticalPadding: 0
            horizontalPadding: 0
            topInset: 0
            bottomInset: 0
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("Advanced")
            onClicked: settingsPage.advancedOpen = !settingsPage.advancedOpen
            Keys.onReturnPressed: clicked()
            Keys.onEnterPressed: clicked()

            background: Item {
                Rectangle {
                    anchors.fill: parent
                    color: Porta.surfaceContainer
                    topLeftRadius: Porta.radiusGroup
                    topRightRadius: Porta.radiusGroup
                    bottomLeftRadius: settingsPage.advancedOpen ? Porta.radiusSmall : Porta.radiusGroup
                    bottomRightRadius: bottomLeftRadius
                }
                Rectangle {
                    anchors.fill: parent
                    color: Porta.surfaceText
                    opacity: advancedToggle.hovered || advancedToggle.visualFocus ? 0.08 : 0
                    topLeftRadius: Porta.radiusGroup
                    topRightRadius: Porta.radiusGroup
                    bottomLeftRadius: settingsPage.advancedOpen ? Porta.radiusSmall : Porta.radiusGroup
                    bottomRightRadius: bottomLeftRadius
                }
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: -4
                    color: "transparent"
                    radius: Porta.radiusGroup + 4
                    border.width: 2
                    border.color: Porta.primary
                    visible: advancedToggle.visualFocus
                }
            }

            contentItem: RowLayout {
                PText {
                    Layout.fillWidth: true
                    Layout.leftMargin: 16
                    text: qsTr("Advanced")
                    size: 16
                    lineHeightPx: 24
                    weight: 500
                }
                PIcon {
                    Layout.rightMargin: 16
                    glyph: settingsPage.advancedOpen ? "chevron_down" : "chevron_right"
                    size: 24
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2
            visible: settingsPage.advancedOpen

            SettingsRow {
                label: qsTr("Display mode")

                PortaSelect {
                    readonly property bool waylandStyle: StreamingPreferences.recommendedFullScreenMode === StreamingPreferences.WM_FULLSCREEN_DESKTOP
                    options: waylandStyle
                             ? [
                                   { "text": qsTr("Full screen"), "value": StreamingPreferences.WM_FULLSCREEN_DESKTOP },
                                   { "text": qsTr("Window"), "value": StreamingPreferences.WM_WINDOWED }
                               ]
                             : [
                                   { "text": qsTr("Full screen"), "value": StreamingPreferences.WM_FULLSCREEN },
                                   { "text": qsTr("Borderless window"), "value": StreamingPreferences.WM_FULLSCREEN_DESKTOP },
                                   { "text": qsTr("Window"), "value": StreamingPreferences.WM_WINDOWED }
                               ]
                    currentValue: waylandStyle && StreamingPreferences.windowMode === StreamingPreferences.WM_FULLSCREEN
                                  ? StreamingPreferences.WM_FULLSCREEN_DESKTOP : StreamingPreferences.windowMode
                    onActivated: (value) => { StreamingPreferences.windowMode = value; settingsPage.save() }
                }
            }

            SettingsRow {
                label: "V-Sync"
                PortaSwitch {
                    checked: StreamingPreferences.enableVsync
                    onToggled: { StreamingPreferences.enableVsync = checked; settingsPage.save() }
                    Accessible.name: "V-Sync"
                }
            }

            SettingsRow {
                label: qsTr("Frame pacing")
                PortaSwitch {
                    checked: StreamingPreferences.framePacing
                    onToggled: { StreamingPreferences.framePacing = checked; settingsPage.save() }
                    Accessible.name: qsTr("Frame pacing")
                }
            }

            SettingsRow {
                label: qsTr("Decoder")
                PortaSelect {
                    options: [
                        { "text": qsTr("Automatic"), "value": StreamingPreferences.VDS_AUTO },
                        { "text": qsTr("Hardware"), "value": StreamingPreferences.VDS_FORCE_HARDWARE },
                        { "text": qsTr("Software"), "value": StreamingPreferences.VDS_FORCE_SOFTWARE }
                    ]
                    currentValue: StreamingPreferences.videoDecoderSelection
                    onActivated: (value) => { StreamingPreferences.videoDecoderSelection = value; settingsPage.save() }
                }
            }

            SettingsRow {
                label: "HDR"
                PortaSwitch {
                    checked: StreamingPreferences.enableHdr
                    onToggled: { StreamingPreferences.enableHdr = checked; settingsPage.save() }
                    Accessible.name: "HDR"
                }
            }

            SettingsRow {
                label: qsTr("4:4:4 color")
                PortaSwitch {
                    checked: StreamingPreferences.enableYUV444
                    onToggled: {
                        StreamingPreferences.enableYUV444 = checked
                        settingsPage.applyRecommendedBitrate()
                        settingsPage.save()
                    }
                    Accessible.name: qsTr("4:4:4 color")
                }
            }

            SettingsRow {
                label: qsTr("Sound channels")
                PortaSelect {
                    options: [
                        { "text": qsTr("Stereo"), "value": StreamingPreferences.AC_STEREO },
                        { "text": "5.1", "value": StreamingPreferences.AC_51_SURROUND },
                        { "text": "7.1", "value": StreamingPreferences.AC_71_SURROUND }
                    ]
                    currentValue: StreamingPreferences.audioConfig
                    onActivated: (value) => { StreamingPreferences.audioConfig = value; settingsPage.save() }
                }
            }

            SettingsRow {
                label: qsTr("Mute when Porta isn't active")
                PortaSwitch {
                    checked: StreamingPreferences.muteOnFocusLoss
                    onToggled: { StreamingPreferences.muteOnFocusLoss = checked; settingsPage.save() }
                    Accessible.name: qsTr("Mute when Porta isn't active")
                }
            }

            SettingsRow {
                label: qsTr("Show statistics")
                description: qsTr("Ctrl+Alt+Shift+S during the session")
                PortaSwitch {
                    checked: StreamingPreferences.showPerformanceOverlay
                    onToggled: { StreamingPreferences.showPerformanceOverlay = checked; settingsPage.save() }
                    Accessible.name: qsTr("Show statistics")
                }
            }

            SettingsRow {
                label: qsTr("Warn when the connection is slow")
                PortaSwitch {
                    checked: StreamingPreferences.connectionWarnings
                    onToggled: { StreamingPreferences.connectionWarnings = checked; settingsPage.save() }
                    Accessible.name: qsTr("Warn when the connection is slow")
                }
            }

            SettingsRow {
                label: qsTr("Keep the screen on")
                PortaSwitch {
                    checked: StreamingPreferences.keepAwake
                    onToggled: { StreamingPreferences.keepAwake = checked; settingsPage.save() }
                    Accessible.name: qsTr("Keep the screen on")
                }
            }

            SettingsRow {
                label: qsTr("Find computers on the network")
                PortaSwitch {
                    checked: StreamingPreferences.enableMdns
                    onToggled: {
                        StreamingPreferences.enableMdns = checked
                        settingsPage.save()
                        // Restart polling so discovery follows the setting.
                        if (window.pollingActive) {
                            ComputerManager.stopPollingAsync()
                            ComputerManager.startPolling()
                        }
                    }
                    Accessible.name: qsTr("Find computers on the network")
                }
            }

            SettingsRow {
                label: qsTr("Language")
                last: true
                PortaSelect {
                    options: [
                        { "text": qsTr("Automatic"), "value": StreamingPreferences.LANG_AUTO },
                        { "text": "Español", "value": StreamingPreferences.LANG_ES },
                        { "text": "English", "value": StreamingPreferences.LANG_EN }
                    ]
                    currentValue: StreamingPreferences.language
                    onActivated: (value) => {
                        if (StreamingPreferences.language === value) return
                        StreamingPreferences.language = value
                        settingsPage.save()
                        if (!StreamingPreferences.retranslate()) {
                            window.showSnackbar(qsTr("Restart Porta to apply the change"), "", null)
                        }
                        else {
                            // Force the back operation to pop any AppView pages that exist.
                            window.clearOnBack = true
                        }
                    }
                }
            }
        }

        // Reset
        ItemDelegate {
            id: resetRow
            Layout.fillWidth: true
            Layout.topMargin: 16
            implicitHeight: 56
            hoverEnabled: true
            padding: 0
            verticalPadding: 0
            horizontalPadding: 0
            topInset: 0
            bottomInset: 0
            onClicked: settingsPage.resetToRecommended()
            Keys.onReturnPressed: clicked()
            Keys.onEnterPressed: clicked()

            background: Item {
                Rectangle {
                    anchors.fill: parent
                    radius: Porta.radiusGroup
                    color: Porta.surfaceContainer
                }
                Rectangle {
                    anchors.fill: parent
                    radius: Porta.radiusGroup
                    color: Porta.surfaceText
                    opacity: resetRow.hovered || resetRow.visualFocus ? 0.08 : 0
                }
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: -4
                    color: "transparent"
                    radius: Porta.radiusGroup + 4
                    border.width: 2
                    border.color: Porta.primary
                    visible: resetRow.visualFocus
                }
            }
            contentItem: PText {
                leftPadding: 16
                text: qsTr("Restore recommended settings")
                weight: 500
                color: Porta.primary
            }
        }

        // Footer: GPL credit stays.
        Text {
            Layout.fillWidth: true
            Layout.topMargin: 24
            Layout.bottomMargin: 32
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            textFormat: Text.StyledText
            color: Porta.surfaceTextVariant
            linkColor: Porta.primary
            font.family: Porta.fontFamily
            font.pixelSize: 12
            text: qsTr("Porta · Based on %1 %2 · GPL v3 license")
                    .arg("<a href=\"https://moonlight-stream.org\" style=\"text-decoration:none\"><b>Moonlight</b></a>")
                    .arg(SystemProperties.versionString)
            onLinkActivated: (link) => Qt.openUrlExternally(link)

            HoverHandler {
                cursorShape: parent.hoveredLink ? Qt.PointingHandCursor : Qt.ArrowCursor
            }
        }
    }

    component SectionLabel: PText {
        property bool first: false
        Layout.fillWidth: true
        leftPadding: 16
        topPadding: first ? 8 : 24
        bottomPadding: 8
        weight: 500
        color: Porta.primary
        Accessible.role: Accessible.Heading
    }
}
