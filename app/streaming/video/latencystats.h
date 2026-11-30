#pragma once

#include <QDateTime>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QSaveFile>
#include <QStandardPaths>

// Independent of the rolling overlay windows: decoder and render threads update
// this recorder under one lock, and teardown reads it after joining both threads.
class SessionLatencyStats
{
public:
    void received(quint64 reassemblyUs, unsigned hostLatencyTenthsMs, unsigned lostFrames)
    {
        QMutexLocker lock(&m_Lock);
        m_Data.received++;
        m_Data.networkDropped += lostFrames;
        m_Data.reassemblyUs += reassemblyUs;
        if (hostLatencyTenthsMs) {
            m_Data.hostSamples++;
            m_Data.hostTenthsMs += hostLatencyTenthsMs;
        }
    }

    void networkRtt(quint32 rttMs, quint32 varianceMs)
    {
        if (!rttMs) return;
        QMutexLocker lock(&m_Lock);
        m_Data.rttMs = rttMs;
        m_Data.rttVarianceMs = varianceMs;
    }

    void decoded(quint64 timeUs)
    {
        QMutexLocker lock(&m_Lock);
        m_Data.decoded++;
        m_Data.decodeUs += timeUs;
    }

    void queued(unsigned depth)
    {
        QMutexLocker lock(&m_Lock);
        m_Data.queueDepth[qMin(depth, 3u)]++;
    }

    void dropped()
    {
        QMutexLocker lock(&m_Lock);
        m_Data.pacerDropped++;
    }

    void rendered(quint64 queueUs, quint64 submitUs)
    {
        QMutexLocker lock(&m_Lock);
        m_Data.rendered++;
        m_Data.queueUs += queueUs;
        m_Data.submitUs += submitUs;
        m_Data.maxQueueUs = qMax(m_Data.maxQueueUs, queueUs);
        m_Data.maxSubmitUs = qMax(m_Data.maxSubmitUs, submitUs);
    }

    void audio(const QJsonObject& report)
    {
        if (report.isEmpty()) return;
        QMutexLocker lock(&m_Lock);
        m_Data.audioDevices.append(report);
    }

    QJsonObject summary(const char* renderer, const char* backend, quint32 rttMs, quint32 rttVarianceMs)
    {
        QMutexLocker lock(&m_Lock);
        if (!rttMs) { rttMs = m_Data.rttMs; rttVarianceMs = m_Data.rttVarianceMs; }
        auto averageMs = [](quint64 us, quint64 frames) -> QJsonValue {
            return frames ? QJsonValue(double(us) / frames / 1000.0) : QJsonValue(QJsonValue::Null);
        };
        QJsonArray depths;
        for (auto count : m_Data.queueDepth) depths.append(double(count));
        return {
            {"audio_devices", m_Data.audioDevices},
            {"ended_utc", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
            {"renderer", QString::fromUtf8(renderer)}, {"backend", QString::fromUtf8(backend)},
            {"received_frames", double(m_Data.received)}, {"decoded_frames", double(m_Data.decoded)},
            {"rendered_frames", double(m_Data.rendered)},
            {"network_dropped_frames", double(m_Data.networkDropped)},
            {"pacer_dropped_frames", double(m_Data.pacerDropped)},
            {"host_processing_mean_ms", averageMs(m_Data.hostTenthsMs * 100, m_Data.hostSamples)},
            {"network_rtt_ms", rttMs ? QJsonValue(int(rttMs)) : QJsonValue(QJsonValue::Null)},
            {"network_rtt_variance_ms", rttMs ? QJsonValue(int(rttVarianceMs)) : QJsonValue(QJsonValue::Null)},
            {"reassembly_mean_ms", averageMs(m_Data.reassemblyUs, m_Data.received)},
            {"decode_mean_ms", averageMs(m_Data.decodeUs, m_Data.decoded)},
            {"queue_mean_ms", averageMs(m_Data.queueUs, m_Data.rendered)},
            {"render_submit_mean_ms", averageMs(m_Data.submitUs, m_Data.rendered)},
            {"queue_max_ms", double(m_Data.maxQueueUs) / 1000.0},
            {"render_submit_max_ms", double(m_Data.maxSubmitUs) / 1000.0},
            {"queue_depth_on_enqueue_0_1_2_3_or_more", depths},
            {"presentation", "Render/submit timing ends at the renderer return; compositor and scanout are not measured."}
        };
    }

    bool save(const char* renderer, const char* backend, quint32 rttMs, quint32 rttVarianceMs)
    {
        auto report = summary(renderer, backend, rttMs, rttVarianceMs);
        if (report.value("received_frames").toDouble() == 0) return true;
        const QString directory = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + "/porta";
        if (!QDir().mkpath(directory)) return false;
        QSaveFile file(directory + "/last-session.log");
        if (!file.open(QIODevice::WriteOnly)) return false;
        if (!file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)) return false;
        const auto contents = QJsonDocument(report).toJson();
        if (file.write(contents) != contents.size()) return false;
        return file.commit();
    }

    void reset()
    {
        QMutexLocker lock(&m_Lock);
        m_Data = {};
    }

private:
    struct Data {
        quint64 received = 0, decoded = 0, rendered = 0;
        quint64 networkDropped = 0, pacerDropped = 0;
        quint64 hostSamples = 0, hostTenthsMs = 0;
        quint64 reassemblyUs = 0, decodeUs = 0, queueUs = 0, submitUs = 0;
        quint64 maxQueueUs = 0, maxSubmitUs = 0;
        quint64 queueDepth[4] = {};
        QJsonArray audioDevices;
        quint32 rttMs = 0, rttVarianceMs = 0;
    } m_Data;
    QMutex m_Lock;
};
