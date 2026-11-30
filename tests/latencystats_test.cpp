#include "../app/streaming/video/latencystats.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QFile>
#include <cassert>
#include <thread>
#include <iostream>

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir directory;
    assert(directory.isValid());
    qputenv("XDG_CACHE_HOME", directory.path().toUtf8());
    SessionLatencyStats stats;
    assert(stats.summary("EGL", "VAAPI", 0, 0)["decode_mean_ms"].isNull());
    assert(stats.save("EGL", "VAAPI", 0, 0));
    QFile file(directory.path() + "/porta/last-session.log");
    assert(!file.exists());
    std::thread decode([&] {
        for (int i = 0; i < 1000; i++) {
            stats.received(500, i % 2 ? 30 : 0, i == 0 ? 2 : 0);
            stats.decoded(400);
        }
    });
    std::thread render([&] {
        for (int i = 0; i < 1000; i++) {
            stats.queued(i % 4);
            if (i % 2) stats.dropped();
            else stats.rendered(100, 200);
        }
    });
    decode.join(); render.join();
    stats.audio({});
    stats.audio({{"device_buffer_ms", 10}, {"queue_target_ms", 20}, {"underruns", 3}});
    stats.networkRtt(3, 1);
    assert(stats.save("EGL", "VAAPI", 0, 0));
    assert(file.open(QIODevice::ReadOnly));
    const auto report = QJsonDocument::fromJson(file.readAll()).object();
    assert(report["network_rtt_ms"].toInt() == 3);
    const auto audio = report["audio_devices"].toArray();
    assert(audio.size() == 1 && audio[0].toObject()["underruns"].toInt() == 3);
    assert(audio[0].toObject()["device_buffer_ms"].toInt() == 10);
    assert(report["received_frames"].toInt() == 1000);
    assert(report["rendered_frames"].toInt() == 500);
    assert(report["pacer_dropped_frames"].toInt() == 500);
    assert(report["network_dropped_frames"].toInt() == 2);
    assert(report["host_processing_mean_ms"].toDouble() == 3.0);
    assert(report["decode_mean_ms"].toDouble() == 0.4);
    assert(report["queue_mean_ms"].toDouble() == 0.1);
    assert(report["render_submit_mean_ms"].toDouble() == 0.2);
    assert(report["queue_depth_on_enqueue_0_1_2_3_or_more"].toArray()[3].toInt() == 250);
    assert(!(file.permissions() & (QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ReadOther | QFileDevice::WriteOther)));
    stats.reset();
    assert(stats.summary("EGL", "VAAPI", 0, 0)["received_frames"].toInt() == 0);
    assert(stats.summary("EGL", "VAAPI", 0, 0)["audio_devices"].toArray().isEmpty());
    std::cout << "Session latency aggregation, concurrency, persistence and reset passed\n";
}
