#include "camera.h"
#include "cameraencoder.h"
#include "camerapipewire.h"
#include <QDir>
#include <QFile>
#include <SDL.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <cerrno>
#include <cstring>
#include <utility>
#include <vector>

namespace {
int cameraIoctl(int fd, unsigned long request, void* value)
{
    int result;
    do { result = ioctl(fd, request, value); } while (result < 0 && errno == EINTR);
    return result;
}

uint64_t cameraClockUs()
{
    timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<uint64_t>(now.tv_sec) * 1000000 + now.tv_nsec / 1000;
}

struct CameraDevice
{
    struct Buffer { void* data; size_t length; };
    int fd = -1;
    bool streaming = false;
    v4l2_format format{};
    std::vector<Buffer> buffers;

    ~CameraDevice()
    {
        if (streaming) {
            v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            cameraIoctl(fd, VIDIOC_STREAMOFF, &type);
        }
        for (const auto& buffer : buffers) munmap(buffer.data, buffer.length);
        if (fd >= 0) close(fd);
    }

    bool openDefault()
    {
        // Enumerate only video nodes, skipping metadata/non-capture nodes. No device
        // is opened until the connected session has opted in to negotiated camera v1.
        for (const auto& name : QDir("/dev").entryList({"video*"}, QDir::System, QDir::Name)) {
            fd = open(QFile::encodeName("/dev/" + name).constData(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
            if (fd < 0) continue;
            v4l2_capability caps{};
            if (cameraIoctl(fd, VIDIOC_QUERYCAP, &caps) == 0) {
                unsigned capabilities = caps.capabilities & V4L2_CAP_DEVICE_CAPS ? caps.device_caps : caps.capabilities;
                const QString card = QString::fromLatin1(reinterpret_cast<const char*>(caps.card),
                                                          strnlen(reinterpret_cast<const char*>(caps.card), sizeof(caps.card)));
                const QString driver = QString::fromLatin1(reinterpret_cast<const char*>(caps.driver),
                                                            strnlen(reinterpret_cast<const char*>(caps.driver), sizeof(caps.driver)));
                bool webcamFormat = false;
                v4l2_fmtdesc supported{};
                supported.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
                for (; supported.index < 256 && cameraIoctl(fd, VIDIOC_ENUM_FMT, &supported) == 0; ++supported.index) {
                    if (supported.pixelformat == V4L2_PIX_FMT_MJPEG || supported.pixelformat == V4L2_PIX_FMT_YUYV)
                        webcamFormat = true;
                }
                if ((capabilities & V4L2_CAP_VIDEO_CAPTURE) && (capabilities & V4L2_CAP_STREAMING) && webcamFormat &&
                    !card.contains("isys", Qt::CaseInsensitive) && !driver.contains("ipu", Qt::CaseInsensitive) &&
                    configure()) return true;
            }
            for (const auto& buffer : buffers) munmap(buffer.data, buffer.length);
            buffers.clear();
            close(fd); fd = -1;
        }
        return false;
    }

    bool configure()
    {
        bool formatSet = false;
        for (auto pixelFormat : {V4L2_PIX_FMT_MJPEG, V4L2_PIX_FMT_YUYV}) {
            format = {};
            format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            format.fmt.pix.width = 1280; format.fmt.pix.height = 720;
            format.fmt.pix.pixelformat = pixelFormat;
            format.fmt.pix.field = V4L2_FIELD_ANY;
            if (cameraIoctl(fd, VIDIOC_S_FMT, &format) == 0 &&
                (format.fmt.pix.pixelformat == V4L2_PIX_FMT_MJPEG || format.fmt.pix.pixelformat == V4L2_PIX_FMT_YUYV)) {
                formatSet = true;
                break;
            }
        }
        const auto& pix = format.fmt.pix;
        if (!formatSet || (pix.pixelformat != V4L2_PIX_FMT_MJPEG && pix.pixelformat != V4L2_PIX_FMT_YUYV) ||
            pix.width < 160 || pix.height < 120 || pix.width > 1920 || pix.height > 1080) return false;
        v4l2_streamparm rate{};
        rate.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        rate.parm.capture.timeperframe.numerator = 1; rate.parm.capture.timeperframe.denominator = 30;
        cameraIoctl(fd, VIDIOC_S_PARM, &rate); // Drivers may choose a lower capture rate.
        v4l2_requestbuffers request{};
        request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        request.memory = V4L2_MEMORY_MMAP; request.count = 2;
        if (cameraIoctl(fd, VIDIOC_REQBUFS, &request) < 0 || request.count < 2 || request.count > 8) return false;
        for (unsigned i = 0; i < request.count; ++i) {
            v4l2_buffer buffer{};
            buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; buffer.memory = V4L2_MEMORY_MMAP; buffer.index = i;
            if (cameraIoctl(fd, VIDIOC_QUERYBUF, &buffer) < 0 || !buffer.length || buffer.length > 16 * 1024 * 1024) return false;
            void* data = mmap(nullptr, buffer.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, buffer.m.offset);
            if (data == MAP_FAILED) return false;
            buffers.push_back({data, buffer.length});
            if (cameraIoctl(fd, VIDIOC_QBUF, &buffer) < 0) return false;
        }
        v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        streaming = cameraIoctl(fd, VIDIOC_STREAMON, &type) == 0;
        return streaming;
    }
};
}

CameraCapture::CameraCapture(CameraPacketizer::Sender send) : m_Send(std::move(send))
{
    setObjectName("Porta camera");
}

CameraCapture::~CameraCapture() { stop(); }
void CameraCapture::stop() { requestStop(); wait(); }

void CameraCapture::run()
{
    if (m_Stopping.load()) return;
    CameraEncoder encoder;
    bool failed = !encoder.isValid();
#ifdef HAVE_PIPEWIRE_CAMERA
    if (!failed && !m_Stopping.load()) {
        auto result = cameraCapturePipeWire(encoder, m_Stopping, m_Send);
        if (result != CameraPipeWireResult::NoCamera) {
            encoder.stop(m_Send);
            if (result == CameraPipeWireResult::Failed && !m_Stopping.load()) {
                SDL_LogWarn(SDL_LOG_CATEGORY_VIDEO, "Camera unavailable: PipeWire capture, encoding or transport failed; continuing stream");
            }
            return;
        }
    }
#endif
    {
        CameraDevice camera;
        if (!failed && !m_Stopping.load()) failed = !camera.openDefault();
        bool forceKey = true;
        uint64_t lastSent = 0;
        while (!failed && !m_Stopping.load()) {
            pollfd ready{camera.fd, POLLIN, 0};
            int result = poll(&ready, 1, 50);
            if (result < 0 && errno == EINTR) continue;
            if (result < 0 || (ready.revents & (POLLERR | POLLHUP | POLLNVAL))) { failed = true; break; }
            if (!result) continue;
            v4l2_buffer latest{};
            bool haveFrame = false;
            // Keep the most recent completed buffer; never encode a capture backlog.
            for (size_t i = 0; i < camera.buffers.size(); ++i) {
                v4l2_buffer next{};
                next.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; next.memory = V4L2_MEMORY_MMAP;
                if (cameraIoctl(camera.fd, VIDIOC_DQBUF, &next) < 0) {
                    if (errno != EAGAIN) failed = true;
                    break;
                }
                if (haveFrame && cameraIoctl(camera.fd, VIDIOC_QBUF, &latest) < 0) { failed = true; break; }
                latest = next; haveFrame = true;
            }
            if (failed || !haveFrame) continue;
            uint64_t now = cameraClockUs();
            uint64_t captured = latest.flags & V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC ?
                        static_cast<uint64_t>(latest.timestamp.tv_sec) * 1000000 + latest.timestamp.tv_usec : now;
            bool stale = captured <= now && now - captured > 100000;
            if (latest.index >= camera.buffers.size() || latest.bytesused > camera.buffers[latest.index].length) failed = true;
            else if (stale || (latest.flags & V4L2_BUF_FLAG_ERROR)) forceKey = true;
            // Pace by capture time with jitter tolerance: a 30 fps camera always passes,
            // a faster one is thinned to about 30 fps.
            else if ((lastSent == 0 || captured - lastSent >= 25000) && !m_Stopping.load()) {
                const auto& pix = camera.format.fmt.pix;
                failed = !encoder.encode(static_cast<const unsigned char*>(camera.buffers[latest.index].data),
                                         latest.bytesused, pix.width, pix.height,
                                         pix.bytesperline ? pix.bytesperline : pix.width * 2,
                                         pix.pixelformat == V4L2_PIX_FMT_MJPEG, captured, forceKey,
                                         [this](const unsigned char* packet, int length) {
                                             return m_Stopping.load() ? -1 : m_Send(packet, length);
                                         });
                lastSent = captured;
                forceKey = cameraClockUs() - now > 33333;
            }
            if (cameraIoctl(camera.fd, VIDIOC_QBUF, &latest) < 0) failed = true;
        }
    } // STREAMOFF, unmap and close the camera before releasing the host source.
    encoder.stop(m_Send);
    if (failed && !m_Stopping.load()) {
        SDL_LogWarn(SDL_LOG_CATEGORY_VIDEO, "Camera unavailable: capture, encoding or transport failed; continuing stream");
    }
}
