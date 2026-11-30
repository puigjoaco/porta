#pragma once

#include <QImage>
#include <QString>
#include <QList>

// Porta's in-stream overlays, drawn with QPainter so they can use the app's
// typeface and icons. Images span the full window width so renderers that
// anchor overlays to a corner still show the panel centered.
namespace PortaOverlay {

struct HintItem {
    QString icon;     // resource path of a white line icon
    QString action;   // e.g. "Minimize"
    QString gesture;  // e.g. "3 fingers down"
};

// Bottom strip with the gesture hint panel 80 logical px above the bottom edge.
QImage renderHint(int pixelWidth, qreal scale, const QList<HintItem>& items, qreal opacity);

// Top strip with the "slow connection" chip 16 logical px below the top edge.
QImage renderSlowConnectionChip(int pixelWidth, qreal scale, const QString& text);

struct CaptureAnimationFrame {
    bool visible;
    qreal opacity, spinnerDegrees;
    unsigned nextTick; // Zero means no timer is needed.
};
CaptureAnimationFrame captureAnimationFrame(unsigned now, unsigned shownAt, unsigned until,
                                             bool muted, bool reducedMotion, bool busy);

// Rasterized only on state/size changes and scheduled animation ticks.
QImage renderCaptureChip(int pixelWidth, qreal scale, int microphone, int camera, const QString& hostName, bool shortcuts, qreal opacity = 1, qreal spinnerDegrees = 0);

}
