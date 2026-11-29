// Offline only: no video device or real camera is opened by this test.
#include "../app/streaming/video/cameraencoder.h"
#include "../app/streaming/video/camera.h"
#include "../moonlight-common-c/moonlight-common-c/src/CameraProtocol.h"
extern "C" {
#include <libavcodec/avcodec.h>
}
#include <QCoreApplication>
#include <cassert>
#include <iostream>
#include <vector>

static uint64_t readLe(const unsigned char* bytes, int count)
{
    uint64_t value = 0;
    for (int i = 0; i < count; ++i) value |= static_cast<uint64_t>(bytes[i]) << (i*8);
    return value;
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    av_log_set_level(AV_LOG_ERROR);
    CameraPacketizer packetizer;
    std::vector<unsigned char> frame(CameraPacketizer::MaxFrame, 0x33);
    frame[0] = frame[1] = frame[2] = 0; frame[3] = 1; frame[4] = 0x65;
    int chunks = 0;
    uint64_t timestamp = 0x123456789abcdef;
    assert(packetizer.send(frame.data(), frame.size(), true, timestamp, [&](const unsigned char* packet, int length) {
        assert(validCameraChunk(packet, length));
        assert(length == 792 && packet[1] == CAMERA_FLAG_KEYFRAME);
        assert(readLe(packet+8, 4) == 0 && readLe(packet+12, 2) == static_cast<unsigned>(chunks));
        assert(readLe(packet+14, 2) == 512 && readLe(packet+16, 8) == timestamp);
        assert(std::memcmp(packet+24, frame.data()+chunks*768, 768) == 0);
        ++chunks;
        return 0;
    }));
    assert(chunks == 512);
    assert(packetizer.send(frame.data(), 769, false, timestamp+1, [&](const unsigned char* packet, int length) {
        assert(validCameraChunk(packet, length) && readLe(packet+8, 4) == 1);
        assert(length == (packet[12] == 0 ? 792 : 25));
        return 0;
    }));
    assert(!packetizer.send(frame.data(), frame.size()+1, false, 0, {}));
    assert(!packetizer.send(frame.data(), 0, false, 0, {}));
    assert(!packetizer.send(frame.data()+4, 10, false, 0, {}));
    assert(packetizer.send(nullptr, 0, false, timestamp+2, [&](const unsigned char* packet, int length) {
        assert(validCameraChunk(packet, length) && length == 24 && packet[1] == CAMERA_FLAG_STOP);
        assert(readLe(packet+8, 4) == 2);
        return 0;
    }));
    assert(!packetizer.send(frame.data(), 1000, true, 0, [](const unsigned char*, int) { return -1; }));

    CameraEncoder encoder;
    assert(encoder.isValid());
    AVCodecContext* decoder = avcodec_alloc_context3(avcodec_find_decoder(AV_CODEC_ID_H264));
    assert(decoder && avcodec_open2(decoder, decoder->codec, nullptr) == 0);
    AVFrame* decoded = av_frame_alloc();
    AVPacket* packet = av_packet_alloc();
    std::vector<unsigned char> reassembled;
    unsigned nextSequence = 0, decodedCount = 0;
    bool expectKey = true;
    auto sink = [&](const unsigned char* chunk, int length) {
        assert(validCameraChunk(chunk, length));
        if (chunk[1] & CAMERA_FLAG_STOP) { assert(readLe(chunk+8, 4) == nextSequence); return 0; }
        assert(readLe(chunk+8, 4) == nextSequence);
        if (readLe(chunk+12, 2) == 0) reassembled.clear();
        reassembled.insert(reassembled.end(), chunk+24, chunk+length);
        if (readLe(chunk+12, 2)+1 == readLe(chunk+14, 2)) {
            assert(reassembled.size() <= CameraPacketizer::MaxFrame);
            if (expectKey) {
                assert(chunk[1] & CAMERA_FLAG_KEYFRAME);
                for (int type : {5, 7, 8}) assert(CameraPacketizer::hasNal(reassembled.data(), reassembled.size(), type));
            }
            assert(av_new_packet(packet, reassembled.size()) == 0);
            std::memcpy(packet->data, reassembled.data(), reassembled.size());
            assert(avcodec_send_packet(decoder, packet) == 0);
            av_packet_unref(packet);
            assert(avcodec_receive_frame(decoder, decoded) == 0);
            assert(decoded->width == 1280 && decoded->height == 720);
            ++decodedCount; ++nextSequence;
        }
        return 0;
    };
    std::vector<unsigned char> yuyv(640*480*2);
    for (size_t i = 0; i < yuyv.size(); i += 4) {
        yuyv[i] = 64; yuyv[i+1] = 128; yuyv[i+2] = 192; yuyv[i+3] = 128;
    }
    for (int i = 0; i < 5; ++i) {
        expectKey = i == 0 || i == 3;
        assert(encoder.encode(yuyv.data(), yuyv.size(), 640, 480, 1280, false, i*33333, expectKey, sink));
    }
    assert(decodedCount == 5);

    // Exercise common laptop MJPEG input in memory as well as raw YUYV.
    const AVCodec* jpegCodec = avcodec_find_encoder(AV_CODEC_ID_MJPEG);
    AVCodecContext* jpeg = avcodec_alloc_context3(jpegCodec);
    jpeg->width = 640; jpeg->height = 480; jpeg->pix_fmt = AV_PIX_FMT_YUVJ420P;
    jpeg->time_base = AVRational{1, 30};
    assert(avcodec_open2(jpeg, jpegCodec, nullptr) == 0);
    AVFrame* input = av_frame_alloc();
    input->width = 640; input->height = 480; input->format = jpeg->pix_fmt;
    assert(av_frame_get_buffer(input, 32) == 0);
    for (int p = 0; p < 3; ++p) {
        for (int row = 0; row < (p ? 240 : 480); ++row) std::memset(input->data[p]+row*input->linesize[p], 128, p ? 320 : 640);
    }
    assert(avcodec_send_frame(jpeg, input) == 0 && avcodec_receive_packet(jpeg, packet) == 0);
    std::vector<unsigned char> jpegBytes(packet->data, packet->data+packet->size);
    av_packet_unref(packet);
    expectKey = true;
    assert(encoder.encode(jpegBytes.data(), jpegBytes.size(), 640, 480, 0, true, 166665, true, sink));
    assert(decodedCount == 6);
    encoder.stop(sink);
    assert(!encoder.encode(yuyv.data(), 10, 640, 480, 1280, false, 0, false, sink));
    // A stop requested before connection success must not open a camera at all.
    CameraCapture cancelled([](const unsigned char*, int) { assert(false); return -1; });
    cancelled.stop(); cancelled.start(); cancelled.wait();
    av_frame_free(&input); av_frame_free(&decoded); av_packet_free(&packet);
    avcodec_free_context(&jpeg); avcodec_free_context(&decoder);
    std::cout << "Camera v1 chunks, bounds, sequence, timestamps, stop and synthetic YUYV/MJPEG -> H264 -> decode passed\n";
}
