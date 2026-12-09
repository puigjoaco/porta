#include "../app/streaming/session.h"
#include <cassert>
#include <iostream>

int main()
{
    const int host420 = SCM_H264 | SCM_HEVC | SCM_AV1_MAIN8;
    const int host444 = host420 | SCM_HEVC_REXT8_444 | SCM_AV1_HIGH8_444 | SCM_H264_HIGH8_444;
    const QList<int> fallback{VIDEO_FORMAT_AV1_MAIN8, VIDEO_FORMAT_H265, VIDEO_FORMAT_H264};
    auto formats = [] {
        SupportedVideoFormatList list;
        list << VIDEO_FORMAT_AV1_HIGH8_444 << VIDEO_FORMAT_AV1_MAIN8
             << VIDEO_FORMAT_H265_REXT8_444 << VIDEO_FORMAT_H265
             << VIDEO_FORMAT_H264_HIGH8_444 << VIDEO_FORMAT_H264;
        return list;
    };
    auto list = formats();
    list.preferYuv444(host444, true, [](int) { return true; });
    assert(list.front() == VIDEO_FORMAT_H265_REXT8_444); // Measured default.
    list.removeByMask(VIDEO_FORMAT_MASK_YUV444);
    assert(list == fallback);
    list = formats();
    list.preferYuv444(host420, true, [](int) { assert(false); return false; });
    assert(list == fallback); // Host has no 4:4:4: no decoder probe needed.
    list = formats();
    list.preferYuv444(host444, true, [](int) { return false; });
    assert(list == fallback); // No local 4:4:4 hardware: retain AV1 4:2:0.
    list = formats();
    list.deprioritizeByMask(VIDEO_FORMAT_MASK_AV1); // Client has no AV1 hardware.
    list.preferYuv444(host444, true, [](int) { return false; });
    assert(list.front() == VIDEO_FORMAT_H265); // Retain HEVC 4:2:0.
    list = formats();
    list.preferYuv444(host444, true, [](int format) { return format == VIDEO_FORMAT_H265_REXT8_444; });
    assert(list.front() == VIDEO_FORMAT_H265_REXT8_444);
    assert(!(list & VIDEO_FORMAT_AV1_HIGH8_444));
    list = formats();
    list.preferYuv444(host444, false, [](int) { return true; });
    assert(list.front() == VIDEO_FORMAT_AV1_HIGH8_444); // Explicit codec order.
    std::cout << "Hardware 4:4:4 preference and stable host/client 4:2:0 fallbacks passed\n";
}
