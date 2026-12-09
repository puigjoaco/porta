// Test-only decoded-video capture. Enable with DEFINES+=PORTA_QUALITY_PROBE.
// Never included in a normal build. Captures must not be used for latency data.
#pragma once

#include <QImage>
#include <QString>
#include <vector>

namespace PortaQualityProbe {
/**
 * @brief Dump eight decoded draws in a separate opt-in passive quality trial.
 * @param x Video viewport origin on the GL framebuffer.
 * @param y Video viewport origin on the GL framebuffer.
 * @param width Video viewport width in physical pixels.
 * @param height Video viewport height in physical pixels.
 */
inline void capture(int x, int y, int width, int height)
{
    static const QString directory = QString::fromLocal8Bit(qgetenv("PORTA_QUALITY_CAPTURE"));
    if (directory.isEmpty()) return;
    static const uint64_t start = LiGetMicroseconds();
    static unsigned count = 0;
    const uint64_t elapsed = LiGetMicroseconds() - start;
    if (count >= 8 || elapsed < 10000000 + count * 500000) return;
    std::vector<unsigned char> pixels(size_t(width) * height * 4);
    glReadPixels(x, y, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    QImage(pixels.data(), width, height, width * 4, QImage::Format_RGBA8888)
        .mirrored().save(directory + QString("/quality-%1.png").arg(count++, 2, 10, QLatin1Char('0')));
}
}
