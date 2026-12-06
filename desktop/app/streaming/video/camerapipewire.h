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
    QString label; // Stable V4L2 card name (node.nick may differ from description).
};

inline bool cameraNodeEligible(const QString& mediaClass, const QString& name,
                               const QString& description, const QString& role)
{
    return mediaClass == "Video/Source" && role != "Screen" &&
            !name.contains("isys", Qt::CaseInsensitive) &&
            !description.contains("isys", Qt::CaseInsensitive);
}

inline bool cameraForwardedSource(const CameraNode& node)
{
    return node.name.contains("porta", Qt::CaseInsensitive) || node.description.contains("porta", Qt::CaseInsensitive) ||
           node.name.contains("sunshine", Qt::CaseInsensitive) || node.description.contains("sunshine", Qt::CaseInsensitive) ||
           node.label.contains("porta", Qt::CaseInsensitive) || node.label.contains("sunshine", Qt::CaseInsensitive);
}

inline int cameraSelectNode(const std::vector<CameraNode>& nodes, const QString& defaultName, const QString& preference = {})
{
    int best = -1;
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (!preference.isEmpty()) {
            if (preference == "description:" + nodes[i].description || preference == "description:" + nodes[i].label) return static_cast<int>(i);
            continue;
        }
        if (cameraForwardedSource(nodes[i])) continue;
        if (!defaultName.isEmpty() && nodes[i].name == defaultName) return static_cast<int>(i);
        if (best < 0 || nodes[i].priority > nodes[best].priority ||
            (nodes[i].priority == nodes[best].priority &&
             (nodes[i].description == "Samsung Intel Camera" || nodes[i].label == "Samsung Intel Camera")))
            best = static_cast<int>(i);
    }
    return best;
}

// Every result is terminal for this attempt. Never bypass portal permissions.
enum class CameraPipeWireResult { NoCamera, Stopped, Failed, Retryable };
CameraPipeWireResult cameraCapturePipeWire(CameraEncoder& encoder, const std::atomic<bool>& stopping,
                                          const CameraPacketizer::Sender& send, const QString& device = {},
                                          const std::function<void(int, int)>& active = {}, bool reportErrors = true,
                                          const std::function<bool()>& keyframeRequested = {},
                                          const std::function<bool()>& cancelled = {},
                                          const std::function<void()>& unavailable = {}, bool waitForRecovery = false);
