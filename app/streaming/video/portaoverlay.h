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

}
