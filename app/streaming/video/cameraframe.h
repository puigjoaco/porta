#pragma once

extern "C" {
#include <libavutil/pixfmt.h>
}
#include <cstddef>
#include <cstdint>

// A mapped camera image, including padded rows and separate or contiguous planes.
// Nothing owns the pixels: the capture buffer must stay dequeued during encode.
struct CameraPlane
{
    const unsigned char* data = nullptr;
    size_t size = 0;
    int stride = 0;
};

struct CameraRawFrame
{
    int width = 0, height = 0;
    AVPixelFormat format = AV_PIX_FMT_NONE;
    AVColorRange colorRange = AVCOL_RANGE_UNSPECIFIED;
    AVColorSpace colorSpace = AVCOL_SPC_UNSPECIFIED;
    const unsigned char* data[4]{};
    int strides[4]{};
};

inline bool cameraRawFrame(int width, int height, AVPixelFormat format,
                           const CameraPlane* planes, unsigned count, CameraRawFrame& frame)
{
    if (!planes || width < 160 || height < 120 || width > 1920 || height > 1080) return false;
    int rowBytes[3] = {width, 0, 0};
    int rows[3] = {height, 0, 0};
    unsigned required = 1;
    switch (format) {
    case AV_PIX_FMT_NV12:
        required = 2; rowBytes[1] = width; rows[1] = height / 2;
        if ((width | height) & 1) return false;
        break;
    case AV_PIX_FMT_YUV420P:
        required = 3; rowBytes[1] = rowBytes[2] = width / 2; rows[1] = rows[2] = height / 2;
        if ((width | height) & 1) return false;
        break;
    case AV_PIX_FMT_YUYV422: case AV_PIX_FMT_UYVY422:
        if (width & 1) return false;
        rowBytes[0] = width * 2; break;
    case AV_PIX_FMT_RGB24: case AV_PIX_FMT_BGR24:
        rowBytes[0] = width * 3; break;
    case AV_PIX_FMT_RGB0: case AV_PIX_FMT_BGR0: case AV_PIX_FMT_RGBA: case AV_PIX_FMT_BGRA:
        rowBytes[0] = width * 4; break;
    default: return false;
    }
    if (count != 1 && count != required) return false;
    frame = {};
    frame.width = width; frame.height = height; frame.format = format;
    size_t offset = 0;
    for (unsigned p = 0; p < required; ++p) {
        const auto& plane = planes[count == 1 ? 0 : p];
        int stride = plane.stride;
        if (count == 1 && p && format == AV_PIX_FMT_YUV420P) stride = (stride + 1) / 2;
        if (!plane.data || stride < rowBytes[p] || stride > 16 * 1024 * 1024) return false;
        size_t start = count == 1 ? offset : 0;
        size_t used = static_cast<size_t>(stride) * (rows[p] - 1) + rowBytes[p];
        if (start > plane.size || used > plane.size - start) return false;
        frame.data[p] = plane.data + start;
        frame.strides[p] = stride;
        offset += static_cast<size_t>(stride) * rows[p];
    }
    return true;
}

// Source PTS is a presentation clock, not necessarily CLOCK_MONOTONIC. Anchor
// its first value locally so a fixed offset does not make every frame stale.
class CameraFrameClock
{
public:
    uint64_t timestamp(uint64_t receivedUs, int64_t sourceNs, bool discontinuity)
    {
        if (sourceNs < 0) return receivedUs;
        uint64_t sourceUs = static_cast<uint64_t>(sourceNs) / 1000;
        if (!m_Initialized || discontinuity) {
            m_SourceOrigin = sourceUs;
            m_LocalOrigin = receivedUs;
            m_Initialized = true;
        }
        if (sourceUs < m_SourceOrigin) return 0;
        uint64_t mapped = m_LocalOrigin + sourceUs - m_SourceOrigin;
        // A source clock jump must not put transport timestamps in the future.
        return mapped > receivedUs ? receivedUs : mapped;
    }

private:
    bool m_Initialized = false;
    uint64_t m_SourceOrigin = 0, m_LocalOrigin = 0;
};
