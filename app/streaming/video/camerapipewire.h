#pragma once

#include "camerapacketizer.h"
#include <QString>
#include <atomic>
#include <vector>

class CameraEncoder;

struct CameraNode
{
    uint32_t id;
    QString target, name, description;
    int priority;
};

inline bool cameraNodeEligible(const QString& mediaClass, const QString& name,
                               const QString& description, const QString& role)
{
    return mediaClass == "Video/Source" && role != "Screen" &&
            !name.contains("isys", Qt::CaseInsensitive) &&
            !description.contains("isys", Qt::CaseInsensitive);
}

inline int cameraSelectNode(const std::vector<CameraNode>& nodes, const QString& defaultName)
{
    int best = -1;
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (!defaultName.isEmpty() && nodes[i].name == defaultName) return static_cast<int>(i);
        if (best < 0 || nodes[i].priority > nodes[best].priority) best = static_cast<int>(i);
    }
    return best;
}

// Only NoCamera permits a V4L2 fallback. Never bypass a busy/denied PipeWire camera.
enum class CameraPipeWireResult { NoCamera, Stopped, Failed };
CameraPipeWireResult cameraCapturePipeWire(CameraEncoder& encoder, const std::atomic<bool>& stopping,
                                          const CameraPacketizer::Sender& send);
