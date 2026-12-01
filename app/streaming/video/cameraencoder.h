#pragma once

#include "camerapacketizer.h"
#include "cameraframe.h"

struct AVCodecContext;
struct AVFrame;
struct SwsContext;

// H.264 Annex-B, 720p30, no B frames or lookahead, SPS/PPS on each IDR.
class CameraEncoder
{
public:
    CameraEncoder();
    ~CameraEncoder();
    CameraEncoder(const CameraEncoder&) = delete;
    CameraEncoder& operator=(const CameraEncoder&) = delete;
    bool isValid() const;
    bool encode(const unsigned char* data, int length, int width, int height, int stride,
                bool mjpeg, uint64_t timestamp, bool forceKey, const CameraPacketizer::Sender& send);
    bool encodeRaw(const CameraRawFrame& frame, uint64_t timestamp, bool forceKey,
                   const CameraPacketizer::Sender& send);
    void stop(const CameraPacketizer::Sender& send);
    uint32_t sequence() const { return m_Packetizer.sequence(); }
    void setSequence(uint32_t sequence) { m_Packetizer.setSequence(sequence); }

private:
    bool sendFrame(const unsigned char* data, int size, bool key, uint64_t timestamp,
                   const CameraPacketizer::Sender& send);
    AVCodecContext* m_Encoder = nullptr;
    AVCodecContext* m_Decoder = nullptr;
    AVFrame* m_Frame = nullptr;
    AVFrame* m_Decoded = nullptr;
    SwsContext* m_Scale = nullptr;
    CameraPacketizer m_Packetizer;
    bool m_NeedsIdr = true;
    int64_t m_FrameNumber = 0;
    uint64_t m_LastTimestamp = 0;
};
