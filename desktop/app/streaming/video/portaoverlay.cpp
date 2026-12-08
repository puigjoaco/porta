#include "portaoverlay.h"

#include <QFont>
#include <QEasingCurve>
#include <QObject>
#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QSvgRenderer>
#include <QtMath>

namespace {
// Fixed dark colors: the content behind the overlays is arbitrary.
const QColor kPanel(0x0E, 0x0E, 0x0F, 230);
const QColor kText(0xF3, 0xF2, 0xEF);
const QColor kTextVariant(0xA5, 0x9D, 0xAE);
const QColor kAccent(0xFF, 0xB2, 0x7A);
const QColor kWarning(0xFF, 0xC2, 0x1A);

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
    const QFont font = interFont(13 * s, 500);
    const QFontMetricsF metrics(font);
    const qreal height = 36 * s;
    const qreal dot = 8 * s;
    const qreal width = 14 * s + dot + 8 * s + metrics.horizontalAdvance(text) + 16 * s;
    const qreal topGap = 14 * s;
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
    painter.drawRoundedRect(chip, 14 * s, 14 * s);

    painter.setBrush(kWarning);
    painter.drawEllipse(QRectF(chip.left() + 14 * s, chip.center().y() - dot / 2, dot, dot));

    painter.setFont(font);
    painter.setPen(kText);
    painter.drawText(QRectF(chip.left() + 14 * s + dot + 8 * s, chip.top(), metrics.horizontalAdvance(text) + 2 * s, height),
                     Qt::AlignLeft | Qt::AlignVCenter, text);
    painter.end();

    return image.convertToFormat(QImage::Format_ARGB32);
}

PortaOverlay::CaptureAnimationFrame PortaOverlay::captureAnimationFrame(unsigned now, unsigned shownAt,
        unsigned until, bool muted, bool reducedMotion, bool busy)
{
    const auto elapsed=now-shownAt;
    const auto remaining=qint32(until-now); // SDL's wrapping 32-bit clock.
    const auto fadeOut=reducedMotion?0:400;
    if(!muted && (!until || remaining<=-fadeOut)) return {false,0,0,0};
    static const QEasingCurve ease=[] {
        QEasingCurve curve(QEasingCurve::BezierSpline);
        curve.addCubicBezierSegment(QPointF(0.2,0.8),QPointF(0.2,1),QPointF(1,1));
        return curve;
    }();
    const qreal opacity=reducedMotion?1:qMin(ease.valueForProgress(qBound(0.0,elapsed/350.0,1.0)),
        muted?1.0:1-ease.valueForProgress(qBound(0.0,-remaining/400.0,1.0)));
    const bool animating=busy || (!reducedMotion && elapsed<350) || (!muted && remaining<=0);
    return {true,opacity,(now%900)*360.0/900,animating?30u:muted?0u:unsigned(qMax(1,remaining))};
}

QImage PortaOverlay::renderCaptureChip(int pixelWidth, qreal scale, int microphone, int camera,
                                       const QString& hostName, bool shortcuts, qreal opacity, qreal spinnerDegrees)
{
    if (pixelWidth <= 0) return {};
    const qreal s=scale;
    const bool narrow=pixelWidth/s<=720;
    const QFont regular=interFont((narrow?12.5:13)*s,500), bold=interFont((narrow?12.5:13)*s,620);
    const QFontMetricsF fm(regular), bm(bold);
    auto state=[&](int value,bool cam) -> QString {
        switch(value) {
        case 1:return QObject::tr("starting…");
        case 2:case 6:return cam?QObject::tr("on", "camera"):QObject::tr("on", "microphone");
        case 3:return QObject::tr("unavailable");
        case 7:return QObject::tr("off", "camera");
        case 8:return QObject::tr("ready", "camera");
        case 9:return QObject::tr("blocked", "camera");
        case 4:return QObject::tr("%1 does not support it").arg(hostName);
        case 5:return QObject::tr("stopping…");
        default:return cam?QObject::tr("off", "camera"):QObject::tr("off", "microphone");
        }
    };
    const QString labels[]={QObject::tr("Microphone:"),QObject::tr("Camera:")};
    const QString states[]={state(microphone,false),state(camera,true)};
    const int values[]={microphone,camera};
    const qreal widths[]={22*s+fm.horizontalAdvance(labels[0])+6*s+bm.horizontalAdvance(states[0]),
                          22*s+fm.horizontalAdvance(labels[1])+6*s+bm.horizontalAdvance(states[1])};
    const qreal maxContent=qMax(40*s,pixelWidth-52*s);
    const bool stacked=widths[0]+widths[1]+24*s>maxContent;
    const bool muted=microphone==6;
    const bool cameraOff=camera==3 || camera==7;
    QString warning;
    if(muted) warning=QObject::tr("Your microphone is muted on this computer");
    if(cameraOff) {
        if(!warning.isEmpty()) warning+='\n';
        warning+=camera==7?QStringLiteral("Cámara apagada (Fn+F11)"):QStringLiteral("Cámara apagada");
    }
    const bool warned=muted || cameraOff;
    const qreal contentWidth=qMin(maxContent,qMax(stacked?qMax(widths[0],widths[1]):widths[0]+widths[1]+24*s,
        qMax(warned?22*s+fm.horizontalAdvance(cameraOff?QStringLiteral("Cámara apagada (Fn+F11)"):warning):0,shortcuts?(narrow?290:510)*s:0)));
    const qreal rowHeight=20*s, statusHeight=stacked?rowHeight*2+4*s:rowHeight;
    const qreal warningHeight=warned?(narrow?54:34)*s+(muted&&cameraOff?22*s:0):0;
    const qreal shortcutHeight=shortcuts?(narrow?52:34)*s:0;
    const QRectF chip((pixelWidth-contentWidth-28*s)/2,14*s,contentWidth+28*s,statusHeight+16*s+warningHeight+shortcutHeight);
    QImage result(pixelWidth,qCeil(chip.bottom()+34*s),QImage::Format_ARGB32_Premultiplied);result.fill(Qt::transparent);
    QPainter p(&result);p.setRenderHint(QPainter::Antialiasing);p.setRenderHint(QPainter::TextAntialiasing);
    p.setOpacity(qBound<qreal>(0,opacity,1));
    drawShadow(p,chip,14*s,24*s,10*s,0.6);
    p.setPen(QPen(QColor("#1AFFFFFF"),s));p.setBrush(QColor("#E60E0E0F"));p.drawRoundedRect(chip,14*s,14*s);
    qreal x=chip.left()+14*s,y=chip.top()+8*s;
    for(int i=0;i<2;i++) {
        if(i==1) {
            if(stacked){x=chip.left()+14*s;y+=rowHeight+4*s;}
            else{p.setBrush(QColor("#59F3F2EF"));p.setPen(Qt::NoPen);p.drawEllipse(QPointF(x+12*s,y+10*s),1.5*s,1.5*s);x+=24*s;}
        }
        const int v=values[i];
        const bool idle=v==0||v==4||v==9;
        const QColor tint=v==3?QColor("#FFC21A"):idle||v==8?QColor("#73F3F2EF"):QColor("#FF7A45");
        if(v==1||v==5){p.setBrush(Qt::NoBrush);p.setPen(QPen(QColor("#2EFFFFFF"),1.8*s));p.drawEllipse(QRectF(x+1*s,y+3*s,13*s,13*s));p.setPen(QPen(tint,1.8*s));p.drawArc(QRectF(x+1*s,y+3*s,13*s,13*s),qRound((30-spinnerDegrees)*16),260*16);}
        else p.drawImage(QRectF(x,y+2*s,16*s,16*s),tintedIcon(QStringLiteral(":/res/porta/v3/icons/")+(i?"cam":"mic")+(idle?"off.svg":".svg"),qCeil(16*s),tint));
        x+=22*s;p.setFont(regular);p.setPen(QColor("#F3F2EF"));p.drawText(QRectF(x,y,contentWidth,rowHeight),Qt::AlignLeft|Qt::AlignVCenter,labels[i]);x+=fm.horizontalAdvance(labels[i])+6*s;
        p.setFont(bold);p.setPen(v==3?QColor("#FFC21A"):idle||v==8?QColor("#B8F3F2EF"):QColor("#F3F2EF"));
        p.drawText(QRectF(x,y,chip.right()-14*s-x,rowHeight),Qt::AlignLeft|Qt::AlignVCenter,bm.elidedText(states[i],Qt::ElideRight,chip.right()-14*s-x));x+=bm.horizontalAdvance(states[i]);
    }
    y=chip.top()+8*s+statusHeight;
    auto divider=[&]{y+=7*s;p.setPen(QPen(QColor("#1AFFFFFF"),s));p.drawLine(QPointF(chip.left()+14*s,y),QPointF(chip.right()-14*s,y));y+=7*s;};
    if(warned){divider();p.drawImage(QRectF(chip.left()+14*s,y+2*s,16*s,16*s),tintedIcon(cameraOff?":/res/porta/v3/icons/camoff.svg":":/res/porta/v3/icons/micoff.svg",qCeil(16*s),QColor("#FFC21A")));p.setFont(regular);p.setPen(QColor("#FFC21A"));p.drawText(QRectF(chip.left()+36*s,y,contentWidth-22*s,warningHeight-14*s),Qt::TextWordWrap|Qt::AlignVCenter,warning);y+=warningHeight-14*s;}
    if(shortcuts){
        divider();
        const auto font=interFont(11*s,500);p.setFont(font);const QFontMetricsF metrics(font);
        qreal cursor=chip.left()+14*s;
        auto key=[&](const QString& text){
            const qreal width=metrics.horizontalAdvance(text)+10*s;
            p.setPen(QPen(QColor("#2EF3F2EF"),s));p.setBrush(QColor("#0DF3F2EF"));
            p.drawRoundedRect(QRectF(cursor,y,width,20*s),5*s,5*s);
            p.setPen(QColor("#B8F3F2EF"));p.drawText(QRectF(cursor,y,width,20*s),Qt::AlignCenter,text);cursor+=width+4*s;
        };
        auto label=[&](const QString& text){p.setPen(QColor("#8CF3F2EF"));p.drawText(QRectF(cursor,y,contentWidth,20*s),Qt::AlignVCenter|Qt::AlignLeft,text);cursor+=metrics.horizontalAdvance(text)+12*s;};
        key("Ctrl");key("Alt");key(QObject::tr("Shift"));label("+");
        if(narrow){cursor=chip.left()+14*s;y+=24*s;}
        key("B");label(QObject::tr("microphone"));key("W");label(QObject::tr("camera"));key("Q");label(QObject::tr("leave"));
    }
    p.end();return result.convertToFormat(QImage::Format_ARGB32);
}
