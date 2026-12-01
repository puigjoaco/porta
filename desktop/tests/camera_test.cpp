// Offline only: no video device or real camera is opened by this test.
#include "../app/streaming/video/cameraencoder.h"
#include "../app/streaming/video/camera.h"
#include "../app/streaming/video/camerapipewire.h"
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

    // Mapped PipeWire layouts: padded contiguous and separate planes must all
    // preserve a red image, including RGB/BGR order and NV12 chroma order.
    for (auto format : {AV_PIX_FMT_NV12, AV_PIX_FMT_YUV420P, AV_PIX_FMT_YUYV422, AV_PIX_FMT_UYVY422,
                        AV_PIX_FMT_RGB24, AV_PIX_FMT_BGR24, AV_PIX_FMT_RGB0, AV_PIX_FMT_BGR0,
                        AV_PIX_FMT_RGBA, AV_PIX_FMT_BGRA}) {
        int bpp = format == AV_PIX_FMT_RGB24 || format == AV_PIX_FMT_BGR24 ? 3 :
                  format == AV_PIX_FMT_NV12 || format == AV_PIX_FMT_YUV420P ? 1 :
                  format == AV_PIX_FMT_YUYV422 || format == AV_PIX_FMT_UYVY422 ? 2 : 4;
        int stride = 640 * bpp + 32;
        std::vector<unsigned char> pixels(stride * 480 * 2, 0);
        for (int y = 0; y < 480; ++y) {
            auto* row = pixels.data() + y * stride;
            for (int x = 0; x < 640; ++x) {
                if (bpp == 1) row[x] = 81;
                else if (format == AV_PIX_FMT_YUYV422) { row[x*2] = 81; row[x*2+1] = x%2 ? 240 : 90; }
                else if (format == AV_PIX_FMT_UYVY422) { row[x*2] = x%2 ? 240 : 90; row[x*2+1] = 81; }
                else {
                    bool bgr = format == AV_PIX_FMT_BGR24 || format == AV_PIX_FMT_BGR0 || format == AV_PIX_FMT_BGRA;
                    row[x*bpp+(bgr ? 2 : 0)] = 255;
                    if (bpp == 4) row[x*bpp+3] = 255;
                }
            }
        }
        if (format == AV_PIX_FMT_NV12) {
            for (int y = 0; y < 240; ++y) for (int x = 0; x < 640; ++x)
                pixels[stride*(480+y)+x] = x%2 ? 240 : 90;
        }
        if (format == AV_PIX_FMT_YUV420P) {
            std::memset(pixels.data()+stride*480, 90, stride/2*240);
            std::memset(pixels.data()+stride*480+stride/2*240, 240, stride/2*240);
        }
        CameraPlane plane{pixels.data(), pixels.size(), stride};
        CameraRawFrame raw;
        assert(cameraRawFrame(640, 480, format, &plane, 1, raw));
        expectKey = true;
        assert(encoder.encodeRaw(raw, decodedCount*33333, true, sink));
        assert(std::abs(decoded->data[0][100*decoded->linesize[0]+100]-81) < 10);
        assert(std::abs(decoded->data[1][50*decoded->linesize[1]+50]-90) < 10);
        assert(std::abs(decoded->data[2][50*decoded->linesize[2]+50]-240) < 10);
        if (bpp == 1) {
            CameraPlane separate[3];
            unsigned count = format == AV_PIX_FMT_NV12 ? 2 : 3;
            for (unsigned p = 0; p < count; ++p) {
                separate[p] = {raw.data[p], static_cast<size_t>(raw.strides[p] * (p ? 240 : 480)), raw.strides[p]};
            }
            assert(cameraRawFrame(640, 480, format, separate, count, raw));
            assert(encoder.encodeRaw(raw, decodedCount*33333, true, sink));
            separate[1].size = 1;
            assert(!cameraRawFrame(640, 480, format, separate, count, raw));
        }
        plane.size = 10;
        assert(!cameraRawFrame(640, 480, format, &plane, 1, raw));
        plane.size = pixels.size(); plane.stride = 1;
        assert(!cameraRawFrame(640, 480, format, &plane, 1, raw));
        plane.stride = -stride;
        assert(!cameraRawFrame(640, 480, format, &plane, 1, raw));
        assert(!cameraRawFrame(641, 480, AV_PIX_FMT_NV12, &plane, 1, raw));
        assert(!cameraRawFrame(640, 480, AV_PIX_FMT_NONE, &plane, 1, raw));
    }
    assert(decodedCount == 18);

    // The real Samsung relay PTS trails CLOCK_MONOTONIC by about 4.8 seconds.
    // Other portal sources start at zero; neither is an old queued frame.
    for (int64_t origin : {int64_t(0), int64_t(5200000000), int64_t(20000000000)}) {
        CameraFrameClock clock;
        assert(clock.timestamp(10000000, origin, false) == 10000000);
        assert(clock.timestamp(10033333, origin + 33333000, false) == 10033333);
        // Source spacing still exposes a frame delayed in a queue by 200 ms.
        assert(clock.timestamp(10266666, origin + 66666000, false) == 10066666);
        assert(clock.timestamp(10300000, 0, true) == 10300000);
        assert(clock.timestamp(10333333, 33333000, false) == 10333333);
        assert(clock.timestamp(10366666, -1, false) == 10366666);
    }

    assert(cameraNodeEligible("Video/Source", "libcamera-ipu7", "Built-in Front Camera", "Camera"));
    assert(!cameraNodeEligible("Video/Source", "v4l2", "Intel IPU7 ISYS Capture 0", "Camera"));
    assert(!cameraNodeEligible("Video/Source", "screen", "Desktop", "Screen"));
    assert(!cameraNodeEligible("Audio/Source", "mic", "Microphone", ""));
    std::vector<CameraNode> nodes{{1, "101", "usb", "USB webcam", 100, {}}, {2, "102", "libcamera", "Front camera", 50, {}}};
    assert(cameraSelectNode(nodes, "libcamera") == 1); // Default wins over priority.
    assert(cameraSelectNode(nodes, "missing") == 0);
    assert(cameraSelectNode({}, "") == -1);
    CameraNode differentlyDescribed{6, "106", "v4l2-device", "PipeWire display name", 100, "Samsung Intel Camera"};
    assert(cameraSelectNode({differentlyDescribed}, "", "description:Samsung Intel Camera") == 0);
    differentlyDescribed.label = "Porta Camera";
    assert(cameraSelectNode({differentlyDescribed}, "v4l2-device") == -1);
    nodes.push_back({3, "103", "sunshine-camera", "Sunshine Camera", 1000, {}});
    nodes.push_back({4, "104", "porta-camera", "Porta Camera", 2000, {}});
    assert(cameraSelectNode(nodes, "porta-camera") == 0);
    assert(cameraSelectNode({nodes[2], nodes[3]}, "") == -1);
    nodes.push_back({5, "105", "v4l2-input-50", "Samsung Intel Camera", 1, {}});
    assert(cameraSelectNode(nodes, "porta-camera") == 0); // Priority fallback, no relay override.
    assert(cameraSelectNode(nodes, "usb") == 0); // OS default beats the Samsung relay.
    nodes.back().priority = nodes[0].priority;
    assert(cameraSelectNode(nodes, "missing") == 4); // Relay only breaks priority ties.
    assert(cameraSelectNode(nodes, "usb") == 0);
    assert(cameraSelectNode(nodes, "usb", "description:Samsung Intel Camera") == 4);
    assert(cameraSelectNode(nodes, "usb", "description:missing") == -1);
    assert(cameraSelectNode(nodes, "usb", "description:Sunshine Camera") == 2);
    // The Samsung relay's native input is 1080p YUY2; the wire stays 720p.
    std::vector<unsigned char> hd(1920 * 1080 * 2, 128);
    expectKey = true;
    assert(encoder.encode(hd.data(), hd.size(), 1920, 1080, 3840, false, 999999, true, sink));
    // Reproduce the high-entropy 720p IDR that previously exceeded MaxFrame.
    std::vector<unsigned char> noise(1280 * 720 * 3 / 2);
    uint32_t random = 1;
    for (auto& byte : noise) {
        random ^= random << 13; random ^= random >> 17; random ^= random << 5;
        byte = random;
    }
    CameraPlane noisePlane{noise.data(), noise.size(), 1280};
    CameraRawFrame noisy;
    assert(cameraRawFrame(1280, 720, AV_PIX_FMT_YUV420P, &noisePlane, 1, noisy));
    for (int i = 0; i < 4; ++i) {
        expectKey = true;
        const auto before = decodedCount;
        assert(encoder.encodeRaw(noisy, 1100000 + i * 33333, true, sink));
        assert(decodedCount == before + 1); // VBV keeps the noisy frame transportable.
    }
    // Exercise the recovery path independently of x264's current rate control.
    const auto beforeDrop = encoder.sequence();
    assert(encoder.sendFrame(frame.data(), CameraPacketizer::MaxFrame + 1, true, 1300000, sink));
    assert(encoder.sequence() == beforeDrop); // No fragment of the bad frame escaped.
    assert(encoder.sendFrame(frame.data(), 10, false, 1333333, sink));
    assert(encoder.sequence() == beforeDrop); // Suppress dependent P frames.
    expectKey = true;
    assert(encoder.encode(yuyv.data(), yuyv.size(), 640, 480, 1280, false, 1366666, false, sink));
    assert(encoder.sequence() == beforeDrop + 1); // Recovery is an independently decodable IDR.
    encoder.stop(sink);
    // An in-stream restart continues after the STOP, which the host keeps as its replay boundary.
    uint32_t afterStop = encoder.sequence(), resumedStop = 0;
    CameraEncoder resumed;
    resumed.setSequence(afterStop);
    resumed.stop([&](const unsigned char* p, int) {
        resumedStop = p[8] | p[9] << 8 | p[10] << 16 | uint32_t(p[11]) << 24;
        return 0;
    });
    assert(afterStop > 0 && resumedStop == afterStop && resumed.sequence() == afterStop + 1);
    assert(!encoder.encode(yuyv.data(), 10, 640, 480, 1280, false, 0, false, sink));
    // A stop requested before connection success must not open a camera at all.
    CameraCapture cancelled([](const unsigned char*, int) { assert(false); return -1; });
    cancelled.stop(); cancelled.start(); cancelled.wait();
    av_frame_free(&input); av_frame_free(&decoded); av_packet_free(&packet);
    avcodec_free_context(&jpeg); avcodec_free_context(&decoder);
    std::cout << "Camera packetization, selection, source clock mapping, mapped YUV/RGB bounds and color conversion -> H264 -> decode passed\n";
}
