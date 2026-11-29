#include "portaoverlay.h"

#include <QFont>
#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QSvgRenderer>
#include <QtMath>

namespace {
// Fixed dark colors: the content behind the overlays is arbitrary.
const QColor kPanel(0x12, 0x10, 0x19, int(0.92 * 255));
const QColor kText(0xEC, 0xE7, 0xEF);
const QColor kTextVariant(0xA5, 0x9D, 0xAE);
const QColor kAccent(0xFF, 0xB2, 0x7A);
const QColor kWarning(0xF2, 0xB3, 0x3D);

QFont interFont(qreal pixelSize, int weight)
{
    QFont font(QStringLiteral("Inter"));
    font.setPixelSize(qMax(1, qRound(pixelSize)));
    // Inter is a variable font; select the instance instead of synthesizing bold.
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    font.setVariableAxis(QFont::Tag("wght"), weight);
#else
    font.setWeight(static_cast<QFont::Weight>(weight));
#endif
    font.setHintingPreference(QFont::PreferNoHinting);
    return font;
}

QImage tintedIcon(const QString& path, int size, const QColor& color)
{
    QImage icon(size, size, QImage::Format_ARGB32_Premultiplied);
    icon.fill(Qt::transparent);
    QSvgRenderer renderer(path);
    QPainter painter(&icon);
    painter.setRenderHint(QPainter::Antialiasing);
    renderer.render(&painter, QRectF(0, 0, size, size));
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(icon.rect(), color);
    return icon;
}

// A soft shadow approximated with stacked translucent rounded rectangles.
void drawShadow(QPainter& painter, const QRectF& rect, qreal radius, qreal spread, qreal offsetY, qreal alpha)
{
    const int steps = 8;
    painter.setPen(Qt::NoPen);
    for (int i = steps; i >= 1; i--) {
        const qreal grow = spread * i / steps;
        QColor color(0, 0, 0);
        color.setAlphaF(alpha / steps);
        painter.setBrush(color);
        painter.drawRoundedRect(rect.adjusted(-grow, -grow + offsetY, grow, grow + offsetY),
                                radius + grow, radius + grow);
    }
}
}

QImage PortaOverlay::renderHint(int pixelWidth, qreal scale, const QList<HintItem>& items, qreal opacity)
{
    if (pixelWidth <= 0 || items.isEmpty() || opacity <= 0) {
        return QImage();
    }

    const qreal s = scale;
    const QFont actionFont = interFont(14 * s, 600);
    const QFont gestureFont = interFont(13 * s, 400);
    const QFontMetricsF actionMetrics(actionFont);
    const QFontMetricsF gestureMetrics(gestureFont);

    const qreal iconSize = 28 * s;
    const qreal iconGap = 12 * s;
    const qreal itemGap = 28 * s;
    const qreal padX = 22 * s;
    const qreal padY = 14 * s;
    const qreal lineAction = 20 * s;
    const qreal lineGesture = 18 * s;
    const qreal contentHeight = qMax(iconSize, lineAction + lineGesture);

    QList<qreal> itemWidths;
    qreal contentWidth = 0;
    for (const HintItem& item : items) {
        const qreal textWidth = qMax(actionMetrics.horizontalAdvance(item.action),
                                     gestureMetrics.horizontalAdvance(item.gesture));
        const qreal width = iconSize + iconGap + textWidth;
        itemWidths.append(width);
        contentWidth += width;
    }
    contentWidth += itemGap * (items.size() - 1);

    const qreal panelWidth = qMin<qreal>(contentWidth + 2 * padX, pixelWidth - 32 * s);
    const qreal panelHeight = contentHeight + 2 * padY;
    const qreal bottomGap = 80 * s;
    const qreal shadowRoom = 24 * s;
    const int imageHeight = qCeil(shadowRoom + panelHeight + bottomGap);

    QImage image(pixelWidth, imageHeight, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::TextAntialiasing);
    painter.setOpacity(opacity);

    const QRectF panel((pixelWidth - panelWidth) / 2, shadowRoom, panelWidth, panelHeight);
    drawShadow(painter, panel, 16 * s, 20 * s, 8 * s, 0.35);
    painter.setPen(Qt::NoPen);
    painter.setBrush(kPanel);
    painter.drawRoundedRect(panel, 16 * s, 16 * s);

    painter.setClipRect(panel.adjusted(padX / 2, 0, -padX / 2, 0));
    qreal x = panel.left() + padX;
    const qreal top = panel.top() + padY;
    for (int i = 0; i < items.size(); i++) {
        const HintItem& item = items[i];
        const QImage icon = tintedIcon(item.icon, qRound(iconSize), kAccent);
        painter.drawImage(QPointF(x, top + (contentHeight - iconSize) / 2), icon);

        const qreal textX = x + iconSize + iconGap;
        const qreal textTop = top + (contentHeight - lineAction - lineGesture) / 2;
        painter.setFont(actionFont);
        painter.setPen(kText);
        painter.drawText(QRectF(textX, textTop, itemWidths[i], lineAction),
                         Qt::AlignLeft | Qt::AlignVCenter, item.action);
        painter.setFont(gestureFont);
        painter.setPen(kTextVariant);
        painter.drawText(QRectF(textX, textTop + lineAction, itemWidths[i], lineGesture),
                         Qt::AlignLeft | Qt::AlignVCenter, item.gesture);

        x += itemWidths[i] + itemGap;
    }
    painter.end();

    return image.convertToFormat(QImage::Format_ARGB32);
}

QImage PortaOverlay::renderSlowConnectionChip(int pixelWidth, qreal scale, const QString& text)
{
    if (pixelWidth <= 0) {
        return QImage();
    }

    const qreal s = scale;
    const QFont font = interFont(14 * s, 500);
    const QFontMetricsF metrics(font);
    const qreal height = 36 * s;
    const qreal dot = 8 * s;
    const qreal width = 14 * s + dot + 8 * s + metrics.horizontalAdvance(text) + 16 * s;
    const qreal topGap = 16 * s;
    const qreal shadowRoom = 24 * s;
    const int imageHeight = qCeil(topGap + height + shadowRoom);

    QImage image(pixelWidth, imageHeight, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::TextAntialiasing);

    const QRectF chip((pixelWidth - width) / 2, topGap, width, height);
    drawShadow(painter, chip, height / 2, 14 * s, 6 * s, 0.3);
    painter.setPen(Qt::NoPen);
    painter.setBrush(kPanel);
    painter.drawRoundedRect(chip, height / 2, height / 2);

    painter.setBrush(kWarning);
    painter.drawEllipse(QRectF(chip.left() + 14 * s, chip.center().y() - dot / 2, dot, dot));

    painter.setFont(font);
    painter.setPen(kText);
    painter.drawText(QRectF(chip.left() + 14 * s + dot + 8 * s, chip.top(), metrics.horizontalAdvance(text) + 2 * s, height),
                     Qt::AlignLeft | Qt::AlignVCenter, text);
    painter.end();

    return image.convertToFormat(QImage::Format_ARGB32);
}
