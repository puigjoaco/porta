#undef NDEBUG
// Check the real SDP attribute list instead of opening a host connection.
#include "../src/SdpGenerator.c"
// Platform.h sets NDEBUG for release builds; keep test assertions active.
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

static PSDP_OPTION findAttribute(PSDP_OPTION head, const char* name) {
    for (PSDP_OPTION option = head; option != NULL; option = option->next) {
        if (strcmp(option->name, name) == 0) {
            return option;
        }
    }
    return NULL;
}

static PSDP_OPTION attributes(int capabilities, int sunshine) {
    memset(&StreamConfig, 0, sizeof(StreamConfig));
    StreamConfig.width = 1920;
    StreamConfig.height = 1080;
    StreamConfig.fps = 60;
    StreamConfig.bitrate = 20000;
    StreamConfig.packetSize = 1392;
    StreamConfig.streamingRemotely = STREAM_CFG_LOCAL;
    StreamConfig.audioConfiguration = AUDIO_CONFIGURATION_STEREO;
    AppVersionQuad[0] = 7;
    AppVersionQuad[1] = 1;
    AppVersionQuad[2] = 431;
    AppVersionQuad[3] = sunshine ? -1 : 0;
    VideoCallbacks.capabilities = capabilities;
    return getAttributesList("127.0.0.1");
}

int main(void) {
    // A client that keeps its own picture opts in; the payload is exactly "1".
    PSDP_OPTION head = attributes(CAPABILITY_DIRECT_SUBMIT | CAPABILITY_PORTA_STATIC_IDLE, 1);
    PSDP_OPTION value = findAttribute(head, "x-porta-video.staticIdle");
    assert(value != NULL && value->payloadLen == 1 && memcmp(value->payload, "1", 1) == 0);
    freeAttributeList(head);

    // Without the capability the host keeps today's repeat frames.
    head = attributes(CAPABILITY_DIRECT_SUBMIT, 1);
    assert(findAttribute(head, "x-porta-video.staticIdle") == NULL);
    freeAttributeList(head);

    // Never sent to non-Sunshine (GameStream) hosts.
    head = attributes(CAPABILITY_PORTA_STATIC_IDLE, 0);
    assert(findAttribute(head, "x-porta-video.staticIdle") == NULL);
    freeAttributeList(head);

    // Automatic camera bootstrap is offered back only with both capabilities.
    CameraProtocolVersion = CaptureDemandProtocolVersion = CameraAutoDemandVersion = 1;
    head = attributes(CAPABILITY_DIRECT_SUBMIT, 1);
    assert(findAttribute(head, "x-ss-camera.version") != NULL);
    assert(findAttribute(head, "x-ss-camera.autoDemand") != NULL);
    freeAttributeList(head);
    CameraAutoDemandVersion = 0;
    head = attributes(CAPABILITY_DIRECT_SUBMIT, 1);
    assert(findAttribute(head, "x-ss-camera.autoDemand") == NULL);
    freeAttributeList(head);
    CameraAutoDemandVersion = 1;
    head = attributes(CAPABILITY_DIRECT_SUBMIT, 0);
    assert(findAttribute(head, "x-ss-camera.autoDemand") == NULL);
    freeAttributeList(head);

    // The capability bit must not collide with the slice count byte.
    assert((CAPABILITY_PORTA_STATIC_IDLE & CAPABILITY_SLICES_PER_FRAME(0xFF)) == 0);

    printf("static idle SDP: ok\n");
    return 0;
}
