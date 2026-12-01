// Keep the checks in Release builds, where CMake defines NDEBUG.
#undef NDEBUG
#include "MicrophoneProtocol.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
    assert(microphoneVersionFromSdp(NULL) == 0);
    assert(microphoneVersionFromSdp("v=0\r\na=x-ss-general.featureFlags:1\r\n") == 0);
    assert(microphoneVersionFromSdp("a=x-ss-microphone.version:1\r\n") == 1);
    assert(microphoneVersionFromSdp("v=0\na=x-ss-microphone.version:1\nother") == 1);
    assert(microphoneVersionFromSdp("a=x-ss-microphone.version:2\n") == 2);
    assert(microphoneVersionFromSdp("a=x-ss-microphone.version:10\n") == 0);
    assert(microphoneVersionFromSdp("a=x-ss-microphone.version:1evil\n") == 0);
    assert(microphoneVersionFromSdp("a=x-other:x-ss-microphone.version:1\n") == 0);
    assert(microphoneVersionFromSdp("a=x-ss-microphone.version-other:1\n") == 0);
    assert(microphoneVersionFromSdp("a=x-ss-microphone.version:1\r\na=x-ss-microphone.version:2\r\n") == 2);
    assert(microphoneVersionFromSdp("a=x-ss-microphone.version:2\na=x-ss-microphone.version:1\n") == 2);
    assert(microphoneVersionFromSdp("a=x-ss-microphone.version:20\n") == 0);
    unsigned char packet[1040], opus[1024] = {0x80, 0xff};
    assert(buildMicrophoneFrame(packet, NULL, 0, 0x12345678, 0x0102030405060708ULL) == 16);
    const unsigned char stop[] = {1,0,0xc0,3,0x78,0x56,0x34,0x12,8,7,6,5,4,3,2,1};
    assert(memcmp(packet, stop, 16) == 0);
    assert(buildMicrophoneFrame(packet, opus, 1024, 1, 960) == 1040);
    assert(packet[1] == 1 && packet[16] == 0x80 && packet[17] == 0xff);
    assert(buildMicrophoneFrame(packet, opus, 1025, 0, 0) == -1);
    assert(buildMicrophoneFrame(packet, opus, -1, 0, 0) == -1);
    assert(buildMicrophoneFrame(packet, NULL, 1, 0, 0) == -1);
    assert(buildMicrophoneFrameVersion(packet, opus, 40, 2, 240, 2) == 56);
    assert(packet[0] == 2 && packet[1] == 1 && packet[2] == 240 && packet[3] == 0);
    assert(buildMicrophoneFrameVersion(packet, NULL, 0, 3, 480, 2) == 16);
    assert(packet[0] == 2 && packet[1] == 0);
    assert(buildMicrophoneFrameVersion(packet, opus, 1, 0, 0, 3) == -1);
    puts("Microphone protocol negotiation and framing passed");
    return 0;
}
