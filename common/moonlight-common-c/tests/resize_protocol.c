#undef NDEBUG
#include "ResizeProtocol.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    assert(resizeVersionFromSdp(NULL) == 0);
    assert(resizeVersionFromSdp("v=0\r\na=x-ss-resize.version:1\r\n") == 1);
    assert(resizeVersionFromSdp("a=x-ss-resize.version:1") == 1);
    const char* bad[] = {"a=x-ss-resize.version:2", "a=x-ss-resize.version:10", "a=x-ss-resize.version:1evil",
        "a=other:x-ss-resize.version:1", " a=x-ss-resize.version:1", "a=x-ss-resize.version-other:1"};
    for (unsigned i = 0; i < sizeof(bad)/sizeof(bad[0]); ++i) assert(!resizeVersionFromSdp(bad[i]));
    unsigned char packet[8];
    const unsigned char expected[] = {0x78,0x56,0x34,0x12,0xa0,0x05,0x30,0x0c};
    assert(buildResizeRequest(packet, 0x12345678, 1440, 3120));
    assert(memcmp(packet, expected, 8) == 0);
    assert(!buildResizeRequest(packet, 0, 1440, 3120));
    assert(!buildResizeRequest(packet, 1, 1441, 3120));
    assert(!buildResizeRequest(packet, 1, 1440, 3119));
    assert(!buildResizeRequest(packet, 1, 254, 3120));
    assert(!buildResizeRequest(packet, 1, 1440, 4098));
    assert(buildResizeRequest(packet, 1, 256, 4096));
    unsigned char result[] = {0x78,0x56,0x34,0x12,0,0,0xa0,0x05,0x30,0x0c,0};
    uint32_t sequence; uint8_t status; uint16_t width, height;
    assert(parseResizeResult(result, 10, &sequence, &status, &width, &height));
    assert(sequence == 0x12345678 && status == 0 && width == 1440 && height == 3120);
    result[4] = 255;
    assert(parseResizeResult(result, 10, &sequence, &status, &width, &height) && status == 255);
    result[5] = 1;
    assert(!parseResizeResult(result, 10, &sequence, &status, &width, &height));
    result[5] = 0;
    assert(!parseResizeResult(NULL, 10, &sequence, &status, &width, &height));
    assert(!parseResizeResult(result, 9, &sequence, &status, &width, &height));
    assert(!parseResizeResult(result, 11, &sequence, &status, &width, &height));
    puts("Resize v1 negotiation, framing, and malformed-result checks passed");
}
