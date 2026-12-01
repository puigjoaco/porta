#include "cameraencoder.h"
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

CameraEncoder::CameraEncoder()
{
    // Use the existing FFmpeg dependency; avoid hardware encoders with delayed output.
    const AVCodec* codec = avcodec_find_encoder_by_name("libx264");
    if (!codec) return;
    m_Encoder = avcodec_alloc_context3(codec);
    if (!m_Encoder) return;
    m_Encoder->width = 1280; m_Encoder->height = 720;
    m_Encoder->pix_fmt = AV_PIX_FMT_YUV420P;
    m_Encoder->color_range = AVCOL_RANGE_MPEG;
    m_Encoder->colorspace = AVCOL_SPC_SMPTE170M;
    m_Encoder->time_base = AVRational{1, 30};
    m_Encoder->framerate = AVRational{30, 1};
    m_Encoder->bit_rate = 2000000;
    // One VBV bucket is safely below the transport's per-frame limit, including
    // Annex-B headers. Bound bursts as well as the average camera bitrate.
    m_Encoder->rc_max_rate = m_Encoder->bit_rate;
    m_Encoder->rc_buffer_size = (CameraPacketizer::MaxFrame / 2) * 8;
    m_Encoder->gop_size = 30;
    m_Encoder->max_b_frames = 0;
    m_Encoder->thread_count = 2;
    m_Encoder->flags |= AV_CODEC_FLAG_LOW_DELAY;
    av_opt_set(m_Encoder->priv_data, "preset", "ultrafast", 0);
    av_opt_set(m_Encoder->priv_data, "tune", "zerolatency", 0);
    av_opt_set(m_Encoder->priv_data, "profile", "baseline", 0);
    av_opt_set(m_Encoder->priv_data, "forced-idr", "1", 0);
    av_opt_set(m_Encoder->priv_data, "x264-params", "repeat-headers=1:annexb=1:scenecut=0", 0);
    if (avcodec_open2(m_Encoder, codec, nullptr) < 0) return;
    m_Frame = av_frame_alloc();
    m_Decoded = av_frame_alloc();
    if (!m_Frame || !m_Decoded) return;
    m_Frame->format = m_Encoder->pix_fmt;
    m_Frame->width = m_Encoder->width; m_Frame->height = m_Encoder->height;
    if (av_frame_get_buffer(m_Frame, 32) < 0) av_frame_free(&m_Frame);
}

CameraEncoder::~CameraEncoder()
{
    sws_freeContext(m_Scale);
    av_frame_free(&m_Frame); av_frame_free(&m_Decoded);
    avcodec_free_context(&m_Decoder); avcodec_free_context(&m_Encoder);
}

bool CameraEncoder::isValid() const
{
    return m_Encoder && avcodec_is_open(m_Encoder) && m_Frame && m_Decoded;
}

bool CameraEncoder::encode(const unsigned char* data, int length, int width, int height, int stride,
                           bool mjpeg, uint64_t timestamp, bool forceKey, const CameraPacketizer::Sender& send)
{
    if (!isValid() || !data || length <= 0 || width < 160 || height < 120 ||
        width > 1920 || height > 1080) return false;
    CameraRawFrame frame;
    if (mjpeg) {
        if (!m_Decoder) {
            const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_MJPEG);
            if (!codec || !(m_Decoder = avcodec_alloc_context3(codec)) ||
                avcodec_open2(m_Decoder, codec, nullptr) < 0) return false;
        }
        AVPacket* packet = av_packet_alloc();
        if (!packet) return false;
        // V4L2 mmap buffers are not padded as FFmpeg requires, so copy before decoding.
        int result = av_new_packet(packet, length);
        if (result >= 0) {
            std::memcpy(packet->data, data, length);
            result = avcodec_send_packet(m_Decoder, packet);
        }
        av_packet_free(&packet);
        if (result < 0 || avcodec_receive_frame(m_Decoder, m_Decoded) < 0) return false;
        width = m_Decoded->width; height = m_Decoded->height;
        if (width < 160 || height < 120 || width > 1920 || height > 1080) return false;
        frame.width = width; frame.height = height;
        frame.format = static_cast<AVPixelFormat>(m_Decoded->format);
        frame.colorRange = m_Decoded->color_range;
        frame.colorSpace = m_Decoded->colorspace;
        for (int i = 0; i < 4; ++i) { frame.data[i] = m_Decoded->data[i]; frame.strides[i] = m_Decoded->linesize[i]; }
    }
    else {
        CameraPlane plane{data, static_cast<size_t>(length), stride};
        if (!cameraRawFrame(width, height, AV_PIX_FMT_YUYV422, &plane, 1, frame)) return false;
    }
    return encodeRaw(frame, timestamp, forceKey, send);
}

bool CameraEncoder::encodeRaw(const CameraRawFrame& frame, uint64_t timestamp, bool forceKey,
                              const CameraPacketizer::Sender& send)
{
    if (!isValid() || !frame.data[0] || frame.width < 160 || frame.height < 120 ||
        frame.width > 1920 || frame.height > 1080 || av_frame_make_writable(m_Frame) < 0) return false;
    m_Scale = sws_getCachedContext(m_Scale, frame.width, frame.height, frame.format, 1280, 720,
                                   AV_PIX_FMT_YUV420P, SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
    const auto* description = av_pix_fmt_desc_get(frame.format);
    if (!m_Scale || !description) return false;
    // Cached contexts can retain the preceding MJPEG frame's full-range setting.
    // Reset it on every input format/range change, and describe the output in H264.
    bool fullRange = frame.colorRange == AVCOL_RANGE_JPEG || (description->flags & AV_PIX_FMT_FLAG_RGB) ||
            frame.format == AV_PIX_FMT_YUVJ420P || frame.format == AV_PIX_FMT_YUVJ422P || frame.format == AV_PIX_FMT_YUVJ444P;
    int colorspace = frame.colorSpace == AVCOL_SPC_BT709 ? SWS_CS_ITU709 :
                     frame.colorSpace == AVCOL_SPC_BT2020_NCL ? SWS_CS_BT2020 :
                     frame.colorSpace == AVCOL_SPC_SMPTE240M ? SWS_CS_SMPTE240M : SWS_CS_DEFAULT;
    if (sws_setColorspaceDetails(m_Scale, sws_getCoefficients(colorspace), fullRange,
                                sws_getCoefficients(SWS_CS_DEFAULT), 0, 0, 1 << 16, 1 << 16) < 0 ||
        sws_scale(m_Scale, frame.data, frame.strides, 0, frame.height, m_Frame->data, m_Frame->linesize) != 720) return false;
    m_Frame->pts = m_FrameNumber++;
    m_Frame->pict_type = (forceKey || m_NeedsIdr) ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
    if (avcodec_send_frame(m_Encoder, m_Frame) < 0) return false;
    AVPacket* packet = av_packet_alloc();
    if (!packet) return false;
    bool ok = true;
    int result;
    while ((result = avcodec_receive_packet(m_Encoder, packet)) >= 0) {
        bool key = CameraPacketizer::hasNal(packet->data, packet->size, 5);
        ok = sendFrame(packet->data, packet->size, key, timestamp, send);
        av_packet_unref(packet);
        if (!ok) break;
    }
    av_packet_free(&packet);
    m_LastTimestamp = timestamp;
    return ok && (result == AVERROR(EAGAIN) || result == AVERROR_EOF);
}

bool CameraEncoder::sendFrame(const unsigned char* data, int size, bool key, uint64_t timestamp,
                              const CameraPacketizer::Sender& send)
{
    if (size > CameraPacketizer::MaxFrame) {
        // Drop before sending any fragments. P frames reference this access unit,
        // so keep capture alive and force a fresh IDR on the next input.
        m_NeedsIdr = true;
        return true;
    }
    if (m_NeedsIdr && !key) return true;
    if (key && !(CameraPacketizer::hasNal(data, size, 7) && CameraPacketizer::hasNal(data, size, 8))) return false;
    const bool ok = m_Packetizer.send(data, size, key, timestamp, send);
    if (ok && key) m_NeedsIdr = false;
    return ok;
}

void CameraEncoder::stop(const CameraPacketizer::Sender& send)
{
    m_Packetizer.send(nullptr, 0, false, m_LastTimestamp, send);
}
