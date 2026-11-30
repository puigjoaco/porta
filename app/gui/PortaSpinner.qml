import QtQuick
import QtQuick.Shapes

import PortaTheme 1.0

// Three-quarter arc spinner (12 px in rows, 18-24 px elsewhere).
Item {
    id: spinner
    property int size: 12
    property real strokeWidth: size >= 24 ? 3 : (size >= 20 ? 2.5 : 2)
    property color color: Porta.primary
    property bool running: visible

    implicitWidth: size
    implicitHeight: size

    Shape {
        id: arc
        anchors.fill: parent
        preferredRendererType: Shape.CurveRenderer

        ShapePath {
            strokeColor: spinner.color
            strokeWidth: spinner.strokeWidth
            fillColor: "transparent"
            capStyle: ShapePath.FlatCap

            PathAngleArc {
                centerX: spinner.size / 2
                centerY: spinner.size / 2
                radiusX: (spinner.size - spinner.strokeWidth) / 2
                radiusY: (spinner.size - spinner.strokeWidth) / 2
                startAngle: 0
                sweepAngle: 270
            }
        }

        RotationAnimator on rotation {
            from: 0
            to: 360
            duration: 1000
            loops: Animation.Infinite
            running: spinner.running && spinner.visible && !Porta.reducedMotion
        }
    }
}
