import QtQuick
import PortaTheme 1.0
Image {
    property real middleStop:0.55
    source:"qrc:/res/porta/v3/light/halo-warm.png"
    opacity:Porta.dark?1:0.34
    fillMode:Image.PreserveAspectFit
}
