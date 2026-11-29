// Integration only: the harness must provide an isolated PipeWire runtime with
// hardware monitors disabled. Never run this on the user's PipeWire instance.
#include "../app/streaming/video/camerapipewire.h"
#include "../app/streaming/video/cameraencoder.h"
#include "../moonlight-common-c/moonlight-common-c/src/CameraProtocol.h"
extern "C" {
#include <libavcodec/avcodec.h>
}
#include <QCoreApplication>
#include <QFileInfo>
#include <cassert>
#include <iostream>
#include <thread>
#include <chrono>

static uint64_t readLe(const unsigned char* bytes, int count)
{
    uint64_t value = 0;
    for (int i = 0; i < count; ++i) value |= uint64_t(bytes[i]) << (i * 8);
    return value;
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    auto root = qEnvironmentVariable("PORTA_CAMERA_PRIVATE_ROOT");
    if (root.isEmpty() || qEnvironmentVariable("PIPEWIRE_RUNTIME_DIR") != root + "/runtime" ||
        qEnvironmentVariable("XDG_RUNTIME_DIR") != root + "/runtime" ||
        !QFileInfo::exists(root + "/synthetic-only")) return 77;
    av_log_set_level(AV_LOG_ERROR);
    CameraEncoder encoder;
    assert(encoder.isValid());
    std::atomic<bool> stopping{false};
    if (app.arguments().contains("--empty")) {
        auto result = cameraCapturePipeWire(encoder, stopping, [](const unsigned char*, int) {
            assert(false); return -1;
        });
        if (result != CameraPipeWireResult::NoCamera) std::cerr << "Unexpected empty result " << int(result) << '\n';
        assert(result == CameraPipeWireResult::NoCamera);
        std::cout << "Private PipeWire: no video source permits fallback\n";
        return 0;
    }
    std::atomic<bool> finished{false};
    std::thread timeout([&] {
        for (int i = 0; i < 100 && !finished.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (!finished.load()) stopping = true;
    });
    unsigned frames = 0, stops = 0, chunks = 0;
    bool failSend = app.arguments().contains("--fail-send");
    uint64_t first = 0, last = 0;
    std::vector<unsigned char> bytes;
    AVCodecContext* decoder = avcodec_alloc_context3(avcodec_find_decoder(AV_CODEC_ID_H264));
    assert(decoder && avcodec_open2(decoder, decoder->codec, nullptr) == 0);
    AVPacket* packet = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    auto sink = [&](const unsigned char* chunk, int length) {
        assert(validCameraChunk(chunk, length));
        if (chunk[1] & CAMERA_FLAG_STOP) { ++stops; return 0; }
        ++chunks;
        if (failSend) return -1;
        if (readLe(chunk+12, 2) == 0) bytes.clear();
        bytes.insert(bytes.end(), chunk+24, chunk+length);
        if (readLe(chunk+12, 2)+1 == readLe(chunk+14, 2)) {
            uint64_t stamp = readLe(chunk+16, 8);
            if (!frames) first = stamp;
            else assert(stamp - last >= 25000);
            last = stamp;
            assert(av_new_packet(packet, bytes.size()) == 0);
            std::memcpy(packet->data, bytes.data(), bytes.size());
            assert(avcodec_send_packet(decoder, packet) == 0);
            av_packet_unref(packet);
            assert(avcodec_receive_frame(decoder, frame) == 0 && frame->width == 1280 && frame->height == 720);
            if (++frames == 20) stopping = true;
        }
        return 0;
    };
    auto result = cameraCapturePipeWire(encoder, stopping, sink);
    finished = true;
    timeout.join();
    if (failSend) assert(result == CameraPipeWireResult::Failed && chunks == 1 && frames == 0);
    else {
        assert(result == CameraPipeWireResult::Stopped);
        assert(frames == 20 && last - first >= 19 * 25000);
    }
    encoder.stop(sink);
    assert(stops == 1);
    av_frame_free(&frame); av_packet_free(&packet); avcodec_free_context(&decoder);
    if (failSend) std::cout << "Private PipeWire: send failure closes camera without fallback\n";
    else std::cout << "Private PipeWire: " << frames << " frames captured, H264 decoded at 720p; capture span "
              << (last-first) << " us; pacing and stop passed\n";
}
