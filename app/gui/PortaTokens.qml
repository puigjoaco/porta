pragma Singleton

import QtQuick

import SystemProperties 1.0

// Porta design tokens (from the Android app's porta_colors.xml).
// The scheme follows the system; Unknown falls back to light.
QtObject {
    readonly property bool dark: appearance !== "system" ? appearance === "dark" : SystemProperties.colorSchemeOverride !== ""
                                 ? SystemProperties.colorSchemeOverride === "dark"
                                 : Application.styleHints.colorScheme === Qt.ColorScheme.Dark
    readonly property bool reducedMotion: SystemProperties.reducedMotion

    property string appearance: "system"
    readonly property color bg: dark ? "#09090A" : "#E6E6E8"
    readonly property color tile: dark ? "#141415" : "#FFFFFF"
    readonly property color tile2: dark ? "#1D1D1F" : "#F1F1F2"
    readonly property color tile3: dark ? "#262628" : "#E6E6E8"
    readonly property color hero: dark ? "#111112" : "#FFFFFF"
    readonly property color edge: dark ? "#0FFFFFFF" : "#0D000000"
    readonly property color edge2: dark ? "#21FFFFFF" : "#1F000000"
    readonly property color ink: dark ? "#F3F2EF" : "#0C0C0D"
    readonly property color ink2: dark ? "#9EF3F2EF" : "#9E0C0C0D"
    readonly property color ink3: dark ? "#66F3F2EF" : "#700C0C0D"
    readonly property color ink4: dark ? "#1AF3F2EF" : "#140C0C0D"
    readonly property color acc: dark ? "#FF5A1F" : "#FF4F12"
    readonly property color accHi: dark ? "#FF7A45" : "#FF6A33"
    readonly property color accInk: dark ? "#170700" : "#140500"
    readonly property color accGlow: dark ? "#8CFF5A1F" : "#73FF4F12"
    readonly property color attn: dark ? "#FFC21A" : "#E0A100"
    readonly property color attnInk: dark ? "#FFC21A" : "#8A5C00"
    readonly property color live: dark ? "#FF2E55" : "#E8193F"
    readonly property color liveBtn: dark ? "#E8194A" : "#E8193F"
    readonly property color solid: dark ? "#F3F2EF" : "#0C0C0D"
    readonly property color solidInk: dark ? "#0B0B0C" : "#FFFFFF"
    readonly property color focus: dark ? "#FF8A50" : "#E6460C"
    readonly property color background: bg
    readonly property color surfaceContainerLow: hero
    readonly property color surfaceContainer: tile
    readonly property color surfaceContainerHigh: tile2
    readonly property color surfaceContainerHighest: tile3
    readonly property color surfaceText: ink
    readonly property color surfaceTextVariant: ink2
    readonly property color outline: ink3
    readonly property color outlineVariant: edge2
    readonly property color primary: acc
    readonly property color primaryContent: accInk
    readonly property color primaryContainer: tile2
    readonly property color primaryContainerContent: ink
    readonly property color secondaryContainer: tile3
    readonly property color secondaryContainerContent: ink
    readonly property color tertiaryContainer: tile2
    readonly property color tertiaryContainerContent: ink
    readonly property color error: attnInk
    readonly property color errorContent: accInk
    readonly property color inverseSurface: solid
    readonly property color inverseSurfaceText: solidInk
    readonly property color inversePrimary: acc
    readonly property color online: dark ? "#FF7A45" : "#E6460C"
    readonly property color warning: attnInk
    readonly property color scrim: dark ? "#8C000000" : "#471E1E28"
    readonly property color shadow: dark ? "#CC000000" : "#471E1E28"

    // State layers
    function hover(base) { return Qt.rgba(base.r, base.g, base.b, 0.08) }
    function pressed(base) { return Qt.rgba(base.r, base.g, base.b, 0.10) }
    function alpha(base, a) { return Qt.rgba(base.r, base.g, base.b, a) }

    // Brand glow strength (halo/door light): 0.6 light, 1.0 dark.
    readonly property real brandGlow: dark ? 1.0 : 0.6

    // Type (Inter, variable). Weights are applied with font.variableAxes.
    readonly property string fontFamily: "Inter"

    // Radii
    readonly property int radiusSmall: 0
    readonly property int radiusDigit: 10
    readonly property int radiusTile: 14
    readonly property int radiusGroup: 18
    readonly property int radiusDialog: 26

    // Layout
    readonly property int contentMaxWidth: 720
    function gutter(width) { return width < 600 ? 16 : 24 }

    // Motion
    readonly property int pageDuration: reducedMotion ? 0 : 300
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
            return { "title": qsTr("Could not open %1").arg(name), "detail": qsTr("Check that %1 is switched on and connected to the internet.").arg(name) }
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
