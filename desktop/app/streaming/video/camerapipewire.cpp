#include "camerapipewire.h"
#include "cameraencoder.h"
#include "cameraportal.h"
#include <unistd.h>
#include <QJsonDocument>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <pipewire/pipewire.h>
#include <pipewire/extensions/metadata.h>
#include <spa/param/video/format-utils.h>
#include <spa/param/buffers.h>
#include <spa/buffer/meta.h>
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <time.h>

namespace {
uint64_t clockUs()
{
    timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<uint64_t>(now.tv_sec) * 1000000 + now.tv_nsec / 1000;
}

AVPixelFormat pixelFormat(spa_video_format format)
{
    switch (format) {
    case SPA_VIDEO_FORMAT_NV12: return AV_PIX_FMT_NV12;
    case SPA_VIDEO_FORMAT_I420: return AV_PIX_FMT_YUV420P;
    case SPA_VIDEO_FORMAT_YUY2: return AV_PIX_FMT_YUYV422;
    case SPA_VIDEO_FORMAT_UYVY: return AV_PIX_FMT_UYVY422;
    case SPA_VIDEO_FORMAT_RGB: return AV_PIX_FMT_RGB24;
    case SPA_VIDEO_FORMAT_BGR: return AV_PIX_FMT_BGR24;
    case SPA_VIDEO_FORMAT_RGBx: return AV_PIX_FMT_RGB0;
    case SPA_VIDEO_FORMAT_BGRx: return AV_PIX_FMT_BGR0;
    case SPA_VIDEO_FORMAT_RGBA: return AV_PIX_FMT_RGBA;
    case SPA_VIDEO_FORMAT_BGRA: return AV_PIX_FMT_BGRA;
    default: return AV_PIX_FMT_NONE;
    }
}

struct Capture
{
    CameraEncoder& encoder;
    const std::atomic<bool>& stopping;
    const CameraPacketizer::Sender& send;
    pw_main_loop* loop = nullptr;
    pw_context* context = nullptr;
    pw_core* core = nullptr;
    pw_registry* registry = nullptr;
    pw_metadata* metadata = nullptr;
    pw_stream* stream = nullptr;
    spa_hook coreListener{}, registryListener{}, metadataListener{}, streamListener{};
    std::vector<CameraNode> nodes;
    QString defaultName, device;
    std::function<void(int, int)> active;
    bool reportedActive = false;
    spa_video_info_raw format{};
    bool failed = false, forceKey = true, connected = false;
    int done = -1;
    uint32_t selected = PW_ID_ANY;
    uint64_t lastSent = 0, lastFrame = 0;

    Capture(CameraEncoder& encoder, const std::atomic<bool>& stopping, const CameraPacketizer::Sender& send,
            const QString& device, const std::function<void(int, int)>& active) :
        encoder(encoder), stopping(stopping), send(send), device(device), active(active) {}

    ~Capture()
    {
        // Close the camera before CameraCapture sends the host's STOP packet.
        if (stream) pw_stream_destroy(stream);
        if (metadata) pw_proxy_destroy(reinterpret_cast<pw_proxy*>(metadata));
        if (registry) pw_proxy_destroy(reinterpret_cast<pw_proxy*>(registry));
        if (core) pw_core_disconnect(core);
        if (context) pw_context_destroy(context);
        if (loop) {
            pw_loop_leave(pw_main_loop_get_loop(loop));
            pw_main_loop_destroy(loop);
        }
    }

    static void coreDone(void* data, uint32_t id, int seq)
    {
        if (id == PW_ID_CORE) static_cast<Capture*>(data)->done = seq;
    }

    static void coreError(void* data, uint32_t, int, int, const char*)
    {
        static_cast<Capture*>(data)->failed = true;
    }

    static int property(void* data, uint32_t subject, const char* key, const char*, const char* value)
    {
        if (subject == PW_ID_CORE && (!key || std::strcmp(key, "default.video.source") == 0)) {
            static_cast<Capture*>(data)->defaultName = value ?
                QJsonDocument::fromJson(value).object().value("name").toString() : QString();
        }
        return 0;
    }

    static void global(void* data, uint32_t id, uint32_t, const char* type,
                       uint32_t version, const spa_dict* props)
    {
        auto& self = *static_cast<Capture*>(data);
        if (!props) return;
        auto prop = [props](const char* key) { return QString::fromUtf8(spa_dict_lookup(props, key)); };
        if (std::strcmp(type, PW_TYPE_INTERFACE_Metadata) == 0 &&
            prop(PW_KEY_METADATA_NAME) == "default" && !self.metadata) {
            self.metadata = static_cast<pw_metadata*>(pw_registry_bind(self.registry, id, type,
                                                          std::min(version, uint32_t(PW_VERSION_METADATA)), 0));
            if (self.metadata) {
                static const pw_metadata_events events = [] {
                    pw_metadata_events e{}; e.version = PW_VERSION_METADATA_EVENTS; e.property = property; return e;
                }();
                pw_metadata_add_listener(self.metadata, &self.metadataListener, &events, &self);
            }
        }
        else if (std::strcmp(type, PW_TYPE_INTERFACE_Node) == 0 &&
                 cameraNodeEligible(prop(PW_KEY_MEDIA_CLASS), prop(PW_KEY_NODE_NAME),
                                    prop(PW_KEY_NODE_DESCRIPTION), prop(PW_KEY_MEDIA_ROLE))) {
            QString target = prop(PW_KEY_OBJECT_SERIAL);
            if (target.isEmpty()) target = prop(PW_KEY_NODE_NAME);
            QString label = prop(PW_KEY_NODE_NICK);
            const QString path = prop("api.v4l2.path");
            const QString basename = QFileInfo(path).fileName();
            bool videoNumber = false;
            basename.mid(5).toUInt(&videoNumber);
            if (path == "/dev/" + basename && basename.startsWith("video") && videoNumber) {
                QFile card("/sys/class/video4linux/" + basename + "/name");
                if (card.open(QIODevice::ReadOnly)) label = QString::fromUtf8(card.readAll()).trimmed();
            }
            self.nodes.push_back({id, target, prop(PW_KEY_NODE_NAME), prop(PW_KEY_NODE_DESCRIPTION),
                                  prop(PW_KEY_PRIORITY_SESSION).toInt(), label});
        }
    }

    static void globalRemove(void* data, uint32_t id)
    {
        auto& self = *static_cast<Capture*>(data);
        self.nodes.erase(std::remove_if(self.nodes.begin(), self.nodes.end(),
                                       [id](const CameraNode& node) { return node.id == id; }), self.nodes.end());
        if (id == self.selected) self.failed = true;
    }

    bool sync()
    {
        int seq = pw_core_sync(core, PW_ID_CORE, 0);
        uint64_t deadline = clockUs() + 1500000;
        while (!failed && !stopping.load() && done != seq && clockUs() < deadline) {
            if (pw_loop_iterate(pw_main_loop_get_loop(loop), 50) < 0) failed = true;
        }
        return !failed && !stopping.load() && done == seq;
    }

    static void stateChanged(void* data, pw_stream_state, pw_stream_state state, const char*)
    {
        auto& self = *static_cast<Capture*>(data);
        if (state == PW_STREAM_STATE_ERROR || (state == PW_STREAM_STATE_UNCONNECTED && self.connected)) self.failed = true;
        if (state == PW_STREAM_STATE_STREAMING) self.connected = true;
    }

    static void paramChanged(void* data, uint32_t id, const spa_pod* param)
    {
        if (id != SPA_PARAM_Format || !param) return;
        auto& self = *static_cast<Capture*>(data);
        uint32_t type = 0, subtype = 0;
        self.format = {};
        if (spa_format_parse(param, &type, &subtype) < 0 || type != SPA_MEDIA_TYPE_video ||
            subtype != SPA_MEDIA_SUBTYPE_raw || spa_format_video_raw_parse(param, &self.format) < 0 ||
            pixelFormat(self.format.format) == AV_PIX_FMT_NONE || self.format.size.width < 160 ||
            self.format.size.height < 120 || self.format.size.width > 1920 || self.format.size.height > 1080) {
            self.failed = true; return;
        }
        self.forceKey = true;
        uint8_t storage[512];
        spa_pod_builder builder = SPA_POD_BUILDER_INIT(storage, sizeof(storage));
        const spa_pod* params[] = {
            static_cast<spa_pod*>(spa_pod_builder_add_object(&builder, SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers,
                SPA_PARAM_BUFFERS_buffers, SPA_POD_CHOICE_RANGE_Int(4, 2, 8),
                SPA_PARAM_BUFFERS_dataType, SPA_POD_CHOICE_FLAGS_Int((1 << SPA_DATA_MemPtr) | (1 << SPA_DATA_MemFd)))),
            static_cast<spa_pod*>(spa_pod_builder_add_object(&builder, SPA_TYPE_OBJECT_ParamMeta, SPA_PARAM_Meta,
                SPA_PARAM_META_type, SPA_POD_Id(SPA_META_Header),
                SPA_PARAM_META_size, SPA_POD_Int(sizeof(spa_meta_header))))
        };
        // CPU-mapped memory only: swscale cannot read opaque DMA buffers.
        if (pw_stream_update_params(self.stream, params, 2) < 0) self.failed = true;
    }

    static void process(void* data)
    {
        auto& self = *static_cast<Capture*>(data);
        pw_buffer* latest = nullptr;
        // Drop queued older images before spending time on conversion and encoding.
        for (unsigned i = 0; i < 8; ++i) {
            pw_buffer* next = pw_stream_dequeue_buffer(self.stream);
            if (!next) break;
            if (latest) pw_stream_queue_buffer(self.stream, latest);
            latest = next;
        }
        if (!latest) return;
        if (!self.failed && !self.stopping.load()) self.consume(latest->buffer);
        pw_stream_queue_buffer(self.stream, latest);
    }

    void consume(const spa_buffer* buffer)
    {
        uint64_t now = clockUs();
        lastFrame = now;
        auto* header = static_cast<spa_meta_header*>(spa_buffer_find_meta_data(buffer, SPA_META_Header, sizeof(spa_meta_header)));
        uint64_t captured = header && header->pts >= 0 ? static_cast<uint64_t>(header->pts) / 1000 : now;
        if (captured > now + 1000000) captured = now;
        if ((header && (header->flags & (SPA_META_HEADER_FLAG_CORRUPTED | SPA_META_HEADER_FLAG_GAP))) ||
            (captured < now && now - captured > 100000)) { forceKey = true; return; }
        if (header && (header->flags & SPA_META_HEADER_FLAG_DISCONT)) forceKey = true;
        if (lastSent && (captured <= lastSent || captured - lastSent < 25000)) return;
        if (buffer->n_datas == 0 || buffer->n_datas > 3) { failed = true; return; }
        CameraPlane planes[3];
        for (uint32_t p = 0; p < buffer->n_datas; ++p) {
            const auto& plane = buffer->datas[p];
            if (!plane.data || !plane.chunk || !plane.maxsize) { failed = true; return; }
            if (plane.chunk->flags & (SPA_CHUNK_FLAG_CORRUPTED | SPA_CHUNK_FLAG_EMPTY)) { forceKey = true; return; }
            uint32_t offset = plane.chunk->offset % plane.maxsize;
            if (plane.chunk->size > plane.maxsize - offset) { failed = true; return; }
            planes[p] = {static_cast<const unsigned char*>(plane.data) + offset, plane.chunk->size, plane.chunk->stride};
        }
        CameraRawFrame frame;
        if (!cameraRawFrame(format.size.width, format.size.height, pixelFormat(format.format), planes, buffer->n_datas, frame)) {
            failed = true; return;
        }
        frame.colorRange = format.color_range == SPA_VIDEO_COLOR_RANGE_0_255 ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
        frame.colorSpace = format.color_matrix == SPA_VIDEO_COLOR_MATRIX_BT709 ? AVCOL_SPC_BT709 :
                           format.color_matrix == SPA_VIDEO_COLOR_MATRIX_BT2020 ? AVCOL_SPC_BT2020_NCL :
                           format.color_matrix == SPA_VIDEO_COLOR_MATRIX_SMPTE240M ? AVCOL_SPC_SMPTE240M : AVCOL_SPC_SMPTE170M;
        failed = !encoder.encodeRaw(frame, captured, forceKey, [this](const unsigned char* packet, int length) {
            return stopping.load() ? -1 : send(packet, length);
        });
        if (!failed && !reportedActive) {
            reportedActive = true;
            if (active) active(format.size.width, format.size.height);
        }
        lastSent = captured;
        forceKey = clockUs() - now > 33333;
    }

    CameraPipeWireResult run()
    {
        // pw_init is process-wide. Never pw_deinit while other libraries may use it.
        static std::once_flag init;
        std::call_once(init, [] { pw_init(nullptr, nullptr); });
        loop = pw_main_loop_new(nullptr);
        if (!loop) return CameraPipeWireResult::Failed;
        pw_loop_enter(pw_main_loop_get_loop(loop));
        context = pw_context_new(pw_main_loop_get_loop(loop), nullptr, 0);
        if (!context) return CameraPipeWireResult::Failed;
        CameraPortal portal;
        int fd = portal.open(stopping);
        if (fd < 0) return stopping.load() ? CameraPipeWireResult::Stopped : CameraPipeWireResult::Failed;
        // PipeWire takes ownership, including on connection failure.
        core = pw_context_connect_fd(context, fd, nullptr, 0);
        if (!core) return CameraPipeWireResult::Failed;
        static const pw_core_events coreEvents = [] {
            pw_core_events e{}; e.version = PW_VERSION_CORE_EVENTS; e.done = coreDone; e.error = coreError; return e;
        }();
        pw_core_add_listener(core, &coreListener, &coreEvents, this);
        registry = pw_core_get_registry(core, PW_VERSION_REGISTRY, 0);
        if (!registry) return CameraPipeWireResult::Failed;
        static const pw_registry_events registryEvents = [] {
            pw_registry_events e{}; e.version = PW_VERSION_REGISTRY_EVENTS;
            e.global = global; e.global_remove = globalRemove; return e;
        }();
        pw_registry_add_listener(registry, &registryListener, &registryEvents, this);
        // The second round trip includes the default metadata bound during enumeration.
        if (!sync() || !sync()) return stopping.load() ? CameraPipeWireResult::Stopped : CameraPipeWireResult::Failed;
        int best = cameraSelectNode(nodes, defaultName, device);
        if (best < 0) return CameraPipeWireResult::NoCamera;
        const auto node = nodes[best];
        selected = node.id;
        stream = pw_stream_new(core, "Porta camera", pw_properties_new(
            PW_KEY_MEDIA_TYPE, "Video", PW_KEY_MEDIA_CATEGORY, "Capture", PW_KEY_MEDIA_ROLE, "Camera",
            PW_KEY_TARGET_OBJECT, node.target.toUtf8().constData(), PW_KEY_NODE_DONT_RECONNECT, "true", nullptr));
        if (!stream) return CameraPipeWireResult::Failed;
        static const pw_stream_events streamEvents = [] {
            pw_stream_events e{}; e.version = PW_VERSION_STREAM_EVENTS;
            e.state_changed = stateChanged; e.param_changed = paramChanged; e.process = process; return e;
        }();
        pw_stream_add_listener(stream, &streamListener, &streamEvents, this);
        uint8_t storage[2048];
        spa_pod_builder builder = SPA_POD_BUILDER_INIT(storage, sizeof(storage));
        spa_rectangle preferred{1920, 1080}, minimum{160, 120}, maximum{1920, 1080};
        spa_fraction rate{30, 1}, minRate{1, 1};
        const spa_pod* params[] = {static_cast<spa_pod*>(spa_pod_builder_add_object(&builder,
            SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
            SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
            SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
            SPA_FORMAT_VIDEO_format, SPA_POD_CHOICE_ENUM_Id(11, SPA_VIDEO_FORMAT_NV12, SPA_VIDEO_FORMAT_NV12,
                SPA_VIDEO_FORMAT_YUY2, SPA_VIDEO_FORMAT_I420, SPA_VIDEO_FORMAT_RGB, SPA_VIDEO_FORMAT_BGR,
                SPA_VIDEO_FORMAT_RGBx, SPA_VIDEO_FORMAT_BGRx, SPA_VIDEO_FORMAT_RGBA, SPA_VIDEO_FORMAT_BGRA, SPA_VIDEO_FORMAT_UYVY),
            SPA_FORMAT_VIDEO_size, SPA_POD_CHOICE_RANGE_Rectangle(&preferred, &minimum, &maximum),
            SPA_FORMAT_VIDEO_framerate, SPA_POD_CHOICE_RANGE_Fraction(&rate, &minRate, &rate)))};
        if (stopping.load()) return CameraPipeWireResult::Stopped;
        if (pw_stream_connect(stream, PW_DIRECTION_INPUT, PW_ID_ANY,
            static_cast<pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS), params, 1) < 0)
            return CameraPipeWireResult::Failed;
        lastFrame = clockUs();
        // No RT_PROCESS flag: callbacks and the encoder run on this camera worker.
        while (!failed && !stopping.load()) {
            if (pw_loop_iterate(pw_main_loop_get_loop(loop), 50) < 0 || clockUs() - lastFrame > 5000000) failed = true;
        }
        return stopping.load() ? CameraPipeWireResult::Stopped : CameraPipeWireResult::Failed;
    }
};
}

CameraPipeWireResult cameraCapturePipeWire(CameraEncoder& encoder, const std::atomic<bool>& stopping,
                                          const CameraPacketizer::Sender& send, const QString& device,
                                          const std::function<void(int, int)>& active)
{
    Capture capture{encoder, stopping, send, device, active};
    return capture.run();
}
