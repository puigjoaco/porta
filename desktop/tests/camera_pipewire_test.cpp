// Integration only: the harness must provide an isolated PipeWire runtime with
// hardware monitors disabled. Never run this on the user's PipeWire instance.
#include "../app/streaming/video/camerapipewire.h"
#include "../app/streaming/video/cameraencoder.h"
#include "../app/streaming/video/camera.h"
#include "../moonlight-common-c/moonlight-common-c/src/CameraProtocol.h"
extern "C" {
#include <libavcodec/avcodec.h>
}
#include <QCoreApplication>
#include <QFileInfo>
#include <QFile>
#include <mutex>
#include "../../linux/src/capture_demand.h"
#include "../moonlight-common-c/moonlight-common-c/src/CaptureDemandProtocol.h"
#include <cassert>
#include <iostream>
#include <thread>
#include <chrono>
#include <pthread.h>
#include <signal.h>

static volatile sig_atomic_t interrupts = 0;
static void interruptLoop(int) { ++interrupts; }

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
    if (app.arguments().contains("--automatic-demand")) {
        using namespace std::chrono_literals;
        std::mutex control;
        capture_demand::gate_t host{3s};
        CAPTURE_DEMAND_STATE transport;
        captureDemandReset(&transport);
        host.negotiate();
        auto now = capture_demand::clock::now();
        std::atomic<unsigned> frames{0}, stops{0}, idrs{0};
        std::atomic<bool> first{true};
        std::atomic<CameraCapture::Status> state{CameraCapture::Status::Starting};
        auto demand = [&](bool wanted) {
            std::lock_guard lock(control);
            host.consumers(wanted, now += 4s);
            auto message = host.take(now += 4s);
            assert(message && *message == wanted);
            captureDemandApply(&transport, CAPTURE_DEMAND_CAMERA, *message);
        };
        demand(false);
        const QString flag = root + "/galaxybook-camera-blocked";
        CameraCapture capture([&](const unsigned char* chunk, int length) {
            std::lock_guard lock(control);
            assert(validCameraChunk(chunk, length));
            if (captureDemandCamera(&transport, chunk) == CAPTURE_DEMAND_DROP) return 0;
            host.data(chunk[1] & CAMERA_FLAG_STOP, now);
            if (chunk[1] & CAMERA_FLAG_STOP) { ++stops; return 0; }
            if (readLe(chunk+12, 2) == 0 && first.exchange(false)) {
                assert(chunk[1] & CAMERA_FLAG_KEYFRAME);
                ++idrs;
            }
            if (readLe(chunk+12, 2)+1 == readLe(chunk+14, 2)) ++frames;
            return 0;
        }, {}, [&] {
            std::lock_guard lock(control);
            return captureDemandCameraWanted(&transport, true);
        }, flag);
        capture.statusChanged = [&](CameraCapture::Status status) { state = status; };
        auto until = [&](auto predicate) {
            for (int i=0; i<400 && !predicate(); ++i) std::this_thread::sleep_for(25ms);
            assert(predicate());
        };
        unsigned checkpoint = 0;
        auto released = [&] {
            std::this_thread::sleep_for(250ms);
            const auto count = frames.load();
            std::cout << "RELEASED " << checkpoint << " frames=" << count << std::endl;
            const QString ack = root + "/release-ack-" + QString::number(checkpoint++);
            until([&] { assert(frames == count); return QFileInfo::exists(ack); });
        };
        auto resumed = [&] {
            const auto count = frames.load();
            until([&] { return state == CameraCapture::Status::Active && frames >= count+3; });
            assert(!first);
        };
        { QFile file(flag); assert(file.open(QIODevice::WriteOnly)); }
        capture.begin({}, true); // Saved camera off is an initial user block.
        until([&] { return state == CameraCapture::Status::SystemBlocked; });
        released(); // Fn+F11 without demand: reported, no portal or retries.
        demand(true);
        until([&] { return state == CameraCapture::Status::SystemBlocked; });
        released(); // Host demand cannot override Fn+F11.
        demand(false);
        until([&] { return state == CameraCapture::Status::SystemBlocked; });
        released(); // Demand leaving keeps Fn+F11 reported and released.
        assert(QFile::remove(flag));
        until([&] { return state == CameraCapture::Status::UserBlocked; });
        { QFile file(flag); assert(file.open(QIODevice::WriteOnly)); }
        until([&] { return state == CameraCapture::Status::SystemBlocked; });
        assert(QFile::remove(flag));
        until([&] { return state == CameraCapture::Status::UserBlocked; });
        capture.setBlocked(false);
        until([&] { return state == CameraCapture::Status::Paused; });
        for (int cycle=0; cycle<3; ++cycle) {
            first = true;
            demand(true);
            resumed();
            const auto stop = stops.load();
            demand(false);
            until([&] { return state == CameraCapture::Status::Paused && stops > stop; });
            released();
        }
        first = true;
        demand(true);
        resumed();
        auto stop = stops.load();
        capture.setBlocked(true);
        until([&] { return state == CameraCapture::Status::UserBlocked && stops > stop; });
        // Demand changes cannot override a user block.
        demand(false);
        demand(true);
        released();
        assert(state == CameraCapture::Status::UserBlocked);
        first = true;
        capture.setBlocked(false);
        resumed();
        stop = stops.load();
        { QFile file(flag); assert(file.open(QIODevice::WriteOnly)); }
        until([&] { return state == CameraCapture::Status::SystemBlocked && stops > stop; });
        capture.setBlocked(false); // Porta cannot clear Fn+F11.
        demand(false);
        demand(true);
        released();
        assert(state == CameraCapture::Status::SystemBlocked);
        first = true;
        assert(QFile::remove(flag));
        resumed();
        // Fn+F11 removal while no host demand must remain released.
        stop = stops.load();
        { QFile file(flag); assert(file.open(QIODevice::WriteOnly)); }
        until([&] { return state == CameraCapture::Status::SystemBlocked && stops > stop; });
        demand(false);
        assert(QFile::remove(flag));
        until([&] { return state == CameraCapture::Status::Paused; });
        released();
        first = true;
        demand(true);
        resumed();
        capture.stop();
        assert(idrs == 7);
        std::cout << "Automatic camera: demand cycles, user block, Fn+F11 priority/removal and first IDRs passed; IDRs=" << idrs << std::endl;
        return 0;
    }
    if (app.arguments().contains("--generic-backoff")) {
        std::atomic<unsigned> unavailable{0};
        CameraCapture capture([](const unsigned char* p, int) { assert(p[1] & CAMERA_FLAG_STOP); return 0; });
        capture.statusChanged = [&](CameraCapture::Status status) {
            if(status == CameraCapture::Status::Unavailable) ++unavailable;
        };
        capture.begin({});
        std::this_thread::sleep_for(std::chrono::seconds(36));
        capture.stop();
        assert(unavailable == 1);
        std::cout << "Generic camera: one unavailable transition across >=30 s retry backoff" << std::endl;
        return 0;
    }
    if (app.arguments().contains("--cancel-enumeration")) {
        std::thread cancellation([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            stopping = true;
        });
        auto start = std::chrono::steady_clock::now();
        auto result = cameraCapturePipeWire(encoder, stopping, [](const unsigned char*, int) {
            assert(false); return -1;
        });
        cancellation.join();
        assert(result == CameraPipeWireResult::Stopped);
        assert(std::chrono::steady_clock::now() - start < std::chrono::seconds(1));
        std::cout << "Private portal: asynchronous camera enumeration cancels promptly\n";
        return 0;
    }
    if (app.arguments().contains("--empty")) {
        auto result = cameraCapturePipeWire(encoder, stopping, [](const unsigned char*, int) {
            assert(false); return -1;
        });
        if (result != CameraPipeWireResult::NoCamera) std::cerr << "Unexpected empty result " << int(result) << '\n';
        assert(result == CameraPipeWireResult::NoCamera);
        std::cout << "Private PipeWire: absent video source reports unavailable (no fallback)\n";
        return 0;
    }
    if (app.arguments().contains("--deny") || app.arguments().contains("--remote-error") || app.arguments().contains("--portal-failed") || app.arguments().contains("--cancel-portal") || app.arguments().contains("--device-missing")) {
        bool cancel = app.arguments().contains("--cancel-portal");
        std::thread cancellation([&] {
            if (cancel) { std::this_thread::sleep_for(std::chrono::milliseconds(150)); stopping = true; }
        });
        auto start = std::chrono::steady_clock::now();
        auto result = cameraCapturePipeWire(encoder, stopping, [](const unsigned char*, int) { assert(false); return -1; },
            app.arguments().contains("--device-missing") ? "description:Unplugged camera" : QString());
        cancellation.join();
        assert(result == (cancel ? CameraPipeWireResult::Stopped : app.arguments().contains("--device-missing") ? CameraPipeWireResult::NoCamera : (app.arguments().contains("--remote-error") || app.arguments().contains("--portal-failed")) ? CameraPipeWireResult::Retryable : CameraPipeWireResult::Failed));
        assert(std::chrono::steady_clock::now() - start < std::chrono::seconds(8));
        std::cout << "Private portal: " << app.arguments().last().toStdString() << " sends no frames; cancellation bounded, no fallback\n";
        return 0;
    }
    if (app.arguments().contains("--recover-device") || app.arguments().contains("--recover-remote") || app.arguments().contains("--recover-default") || app.arguments().contains("--worker-fail-send")) {
        const bool sendFailure = app.arguments().contains("--worker-fail-send");
        const unsigned targetActive = (app.arguments().contains("--recover-remote") || app.arguments().contains("--recover-default")) ? 2 : 1;
        std::atomic<unsigned> active{0}, frames{0};
        std::atomic<bool> unavailable{false};
        CameraCapture capture([&](const unsigned char* packet, int) {
            if (packet[1] & CAMERA_FLAG_STOP) return 0;
            if (sendFailure) return -1;
            if (readLe(packet+12, 2)+1 == readLe(packet+14, 2)) ++frames;
            return 0;
        });
        capture.stateChanged = [&](bool on) {
            if (on) {
                ++active;
                std::cout << "Recovery active " << active.load() << std::endl;
            } else { unavailable = true; assert(sendFailure || app.arguments().contains("--recover-device") || app.arguments().contains("--recover-remote") || app.arguments().contains("--recover-default")); }
        };
        capture.begin(app.arguments().contains("--recover-default") ? QString() : QStringLiteral("description:Samsung Intel Camera"));
        if (sendFailure) {
            for (int i=0; i<120 && !unavailable; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(25));
            assert(unavailable);
            capture.requestStop();
            assert(capture.wait(1000));
            assert(active == 0);
        } else {
            for (int i = 0; i < (targetActive == 2 ? 6000 : 750) && active < targetActive; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
            assert(active == targetActive && frames > 0);
            capture.requestStop();
            assert(capture.wait(1000));
        }
        std::cout << "Private camera worker: " << (sendFailure ? "transport failure terminal" : "automatic capture recovery") << std::endl;
        return 0;
    }
    if (app.arguments().contains("--retry-stop")) {
        CameraCapture capture([](const unsigned char*, int) { return 0; });
        capture.begin({});
        std::this_thread::sleep_for(std::chrono::milliseconds(5200));
        auto start = std::chrono::steady_clock::now();
        capture.requestStop();
        assert(capture.wait(500));
        assert(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(500));
        std::cout << "Private camera worker: stop cancels device recovery wait immediately" << std::endl;
        return 0;
    }
    if (app.arguments().contains("--capture-retry")) {
        unsigned cycles = 0;
        std::atomic<unsigned> frames{0}, active{0};
        CameraCapture capture([&](const unsigned char* packet, int) {
            if (!(packet[1] & CAMERA_FLAG_STOP) && readLe(packet+12, 2)+1 == readLe(packet+14, 2)) ++frames;
            return 0;
        });
        capture.stateChanged = [&](bool on) { assert(on); ++active; };
        for (; cycles < 2; ++cycles) {
            frames = 0;
            capture.begin(app.arguments().contains("--recover-default") ? QString() : QStringLiteral("description:Samsung Intel Camera"));
            for (int i = 0; i < 100 && frames < 3; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
            capture.requestStop();
            assert(capture.wait(3000));
            assert(frames >= 3);
        }
        assert(active == 2);
        std::cout << "Private PipeWire: camera worker stop/restart opens a fresh portal attempt and sends frames twice\n";
        return 0;
    }
    const bool injectInterrupts = app.arguments().contains("--interrupt-loop");
    const auto captureThread = pthread_self();
    if (injectInterrupts) {
        struct sigaction action{};
        action.sa_handler = interruptLoop;
        sigemptyset(&action.sa_mask);
        assert(sigaction(SIGUSR1, &action, nullptr) == 0);
    }
    std::atomic<bool> finished{false};
    std::thread timeout([&] {
        for (int i = 0; i < 100 && !finished.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (injectInterrupts && !finished.load()) pthread_kill(captureThread, SIGUSR1);
        }
        if (!finished.load()) stopping = true;
    });
    unsigned frames = 0, stops = 0, chunks = 0;
    bool revoke = app.arguments().contains("--revoke") || app.arguments().contains("--unplug");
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
            if (++frames == 20 && !revoke) stopping = true;
        }
        return 0;
    };
    bool negotiated1080 = false;
    auto result = cameraCapturePipeWire(encoder, stopping, sink, {}, [&](int width, int height) {
        std::cout << "Negotiated " << width << "x" << height << std::endl;
        assert(width == 1920 && height == 1080);
        negotiated1080 = true;
    });
    finished = true;
    timeout.join();
    if (injectInterrupts) {
        assert(interrupts > 0);
        std::cout << "Private capture tolerates interrupted PipeWire loop (" << interrupts << " signals)" << std::endl;
    }
    if (revoke) assert(result == CameraPipeWireResult::Retryable && frames > 0);
    else if (failSend) assert(result == CameraPipeWireResult::Failed && chunks == 1 && frames == 0);
    else {
        assert(result == CameraPipeWireResult::Stopped);
        assert(negotiated1080);
        assert(frames == 20 && last - first >= 19 * 25000);
    }
    encoder.stop(sink);
    assert(stops == 1);
    av_frame_free(&frame); av_packet_free(&packet); avcodec_free_context(&decoder);
    if (revoke) std::cout << "Private capture: revocation/unplug disconnects after " << frames << " frames without fallback\n";
    else if (failSend) std::cout << "Private PipeWire: send failure closes camera without fallback\n";
    else std::cout << "Private PipeWire: " << frames << " frames captured, H264 decoded at 720p; capture span "
              << (last-first) << " us; pacing and stop passed\n";
}
