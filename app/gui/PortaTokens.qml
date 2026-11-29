pragma Singleton

import QtQuick

import SystemProperties 1.0

// Porta design tokens (from the Android app's porta_colors.xml).
// The scheme follows the system; Unknown falls back to light.
QtObject {
    readonly property bool dark: SystemProperties.colorSchemeOverride !== ""
                                 ? SystemProperties.colorSchemeOverride === "dark"
                                 : Application.styleHints.colorScheme === Qt.ColorScheme.Dark
    readonly property bool reducedMotion: SystemProperties.reducedMotion

    // Color
    readonly property color background: dark ? "#121019" : "#FBF8F4"
    readonly property color surfaceContainerLow: dark ? "#18151F" : "#F6F1EB"
    readonly property color surfaceContainer: dark ? "#1C1924" : "#F1EBE4"
    readonly property color surfaceContainerHigh: dark ? "#26222E" : "#EBE4DC"
    readonly property color surfaceContainerHighest: dark ? "#312C39" : "#E5DDD4"
    readonly property color surfaceText: dark ? "#ECE7EF" : "#1B1720"
    readonly property color surfaceTextVariant: dark ? "#A59DAE" : "#5E5765"
    readonly property color outline: dark ? "#6E6779" : "#8A8290"
    readonly property color outlineVariant: dark ? "#3A3444" : "#D8CFC6"
    readonly property color primary: dark ? "#FFB27A" : "#A8401B"
    readonly property color primaryContent: dark ? "#3A1606" : "#FFFFFF"
    readonly property color primaryContainer: dark ? "#5A2410" : "#FFDCC8"
    readonly property color primaryContainerContent: dark ? "#FFDCC8" : "#3A1406"
    readonly property color secondaryContainer: dark ? "#6A2338" : "#FFD9E0"
    readonly property color secondaryContainerContent: dark ? "#FFD9E0" : "#3E0418"
    readonly property color tertiaryContainer: dark ? "#44328A" : "#E6DEFF"
    readonly property color tertiaryContainerContent: dark ? "#E6DEFF" : "#1A0A55"
    readonly property color error: dark ? "#FFB4AB" : "#BA1A1A"
    readonly property color errorContent: dark ? "#690005" : "#FFFFFF"
    readonly property color inverseSurface: dark ? "#ECE7EF" : "#302B33"
    readonly property color inverseSurfaceText: dark ? "#2A2631" : "#F5EFF2"
    readonly property color inversePrimary: dark ? "#A8401B" : "#FFB27A"
    readonly property color online: dark ? "#5FD39A" : "#1E7F4F"
    readonly property color warning: dark ? "#F2B33D" : "#8A5A00"
    readonly property color scrim: dark ? Qt.rgba(0, 0, 0, 0.5) : Qt.rgba(0, 0, 0, 0.32)
    readonly property color shadow: dark ? Qt.rgba(0, 0, 0, 0.45) : Qt.rgba(0.106, 0.09, 0.125, 0.16)

    // State layers
    function hover(base) { return Qt.rgba(base.r, base.g, base.b, 0.08) }
    function pressed(base) { return Qt.rgba(base.r, base.g, base.b, 0.10) }
    function alpha(base, a) { return Qt.rgba(base.r, base.g, base.b, a) }

    // Brand glow strength (halo/door light): 0.6 light, 1.0 dark.
    readonly property real brandGlow: dark ? 1.0 : 0.6

    // Type (Inter, variable). Weights are applied with font.variableAxes.
    readonly property string fontFamily: "Inter"

    // Radii
    readonly property int radiusSmall: 4
    readonly property int radiusDigit: 8
    readonly property int radiusTile: 12
    readonly property int radiusGroup: 16
    readonly property int radiusDialog: 28

    // Layout
    readonly property int contentMaxWidth: 720
    function gutter(width) { return width < 600 ? 16 : 24 }

    // Motion
    readonly property int pageDuration: reducedMotion ? 0 : 150
    readonly property int fadeDuration: reducedMotion ? 0 : 200

    // "hace 5 min", "ayer", "25 nov"... (Android PortaViews.subtitle)
    function lastUsedText(ms) {
        if (!ms || ms <= 0) {
            return qsTr("not used yet")
        }
        var now = new Date()
        var then = new Date(ms)
        var minutes = Math.floor((now.getTime() - ms) / 60000)
        if (minutes < 1) {
            return qsTr("Now")
        }
        if (minutes < 60) {
            return qsTr("%1 min ago").arg(minutes)
        }
        var startOfToday = new Date(now.getFullYear(), now.getMonth(), now.getDate()).getTime()
        if (ms >= startOfToday) {
            return qsTr("%1 h ago").arg(Math.floor(minutes / 60))
        }
        if (ms >= startOfToday - 86400000) {
            return qsTr("yesterday")
        }
        var months = [qsTr("Jan"), qsTr("Feb"), qsTr("Mar"), qsTr("Apr"), qsTr("May"), qsTr("Jun"),
                      qsTr("Jul"), qsTr("Aug"), qsTr("Sep"), qsTr("Oct"), qsTr("Nov"), qsTr("Dec")]
        var text = qsTr("%1 %2", "day month").arg(then.getDate()).arg(months[then.getMonth()])
        if (then.getFullYear() !== now.getFullYear()) {
            text += " " + then.getFullYear()
        }
        return text
    }

    // Failure pages (Session.FailureKind values, plus "desktopMissing").
    // Returns { title, detail }.
    function failureText(kind, name, detail) {
        switch (kind) {
        case 1: // FK_NO_RESPONSE
            return { "title": qsTr("%1 isn't responding").arg(name), "detail": "" }
        case 2: // FK_SERVICE
            return { "title": qsTr("Porta isn't running on %1").arg(name), "detail": "" }
        case 3: // FK_REVOKED
            return { "title": qsTr("%1 no longer recognizes this device").arg(name), "detail": "" }
        case 4: // FK_CONNECTION
            return { "title": qsTr("Couldn't open the connection"),
                     "detail": detail ? qsTr("Blocked ports: %1.").arg(detail) : "" }
        case 5: // FK_TIMEOUT
            return { "title": qsTr("Couldn't open the connection"),
                     "detail": qsTr("%1 took too long to respond.").arg(name) }
        case 6: // FK_LOST
            return { "title": qsTr("Connection to %1 was lost").arg(name), "detail": "" }
        case "desktopMissing":
            return { "title": qsTr("Desktop isn't available on %1").arg(name), "detail": "" }
        default: // FK_OTHER and messages without a known cause
            return { "title": qsTr("Couldn't open the connection"), "detail": detail || "" }
        }
    }

    function routeText(route) {
        switch (route) {
        case 1: return qsTr("Local network")
        case 2: return "Tailscale"
        case 3: return qsTr("Internet")
        default: return ""
        }
    }
}
