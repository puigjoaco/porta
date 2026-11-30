#undef NDEBUG
// Capture the real send thread's serialized packets instead of opening a host connection.
#define sendInputPacketOnControlStream captureInputPacket
#define flushInputOnControlStream captureFlush
#include "../src/InputStream.c"
// Platform.h sets NDEBUG for release builds; keep test assertions active.
#undef NDEBUG
#include <assert.h>
#include <stdio.h>

static PACKET_HOLDER captured[32];
static int capturedCount;

int captureInputPacket(unsigned char* data, int length, uint8_t channelId, uint32_t flags, bool moreData) {
    assert(capturedCount < 32 && length <= sizeof(captured[0].packet));
    assert(channelId == CTRL_CHANNEL_MOUSE && flags == ENET_PACKET_FLAG_RELIABLE);
    memcpy(&captured[capturedCount++].packet, data, length);
    return 0;
}

void captureFlush(void) {}

static void expectPosition(int index, bool touch, short x, short y) {
    PNV_ABS_MOUSE_MOVE_PACKET packet = &captured[index].packet.mouseMoveAbs;
    assert(packet->header.magic == LE32(MOUSE_MOVE_ABS_MAGIC));
    const unsigned char* wire = (const unsigned char*)packet;
    assert(wire[12] == (touch ? 0x54 : 0));
    assert(wire[13] == (touch ? 0x53 : 0));
    assert(BE16(packet->x) == x && BE16(packet->y) == y);
    assert(BE16(packet->width) == 1919 && BE16(packet->height) == 1079);
}

static void expectButton(int index, char action, int button) {
    PNV_MOUSE_BUTTON_PACKET packet = &captured[index].packet.mouseButton;
    assert(packet->header.magic == LE32(action + 1));
    assert(packet->button == button);
}

int main(void) {
    assert(PltCreateMutex(&batchedInputMutex) == 0);
    LbqInitializeLinkedBlockingQueue(&packetQueue, MAX_QUEUED_INPUT_PACKETS);
    LbqInitializeLinkedBlockingQueue(&packetHolderFreeList, MAX_QUEUED_INPUT_PACKETS);
    initialized = encryptedControlStream = true;
    AppVersionQuad[0] = 7;

    // Coalesce within a source, but preserve touch -> physical -> touch snapshots.
    assert(LiSendMousePositionEvent(100, 200, 1920, 1080) == 0);
    assert(LiSendMousePositionEvent(110, 210, 1920, 1080) == 0);
    assert(LiSendTouchAsMousePositionEvent(200, 300, 1920, 1080) == 0);
    assert(LiSendTouchAsMousePositionEvent(220, 320, 1920, 1080) == 0);
    assert(LiSendMousePositionEvent(300, 400, 1920, 1080) == 0);
    assert(LiSendTouchAsMousePositionEvent(400, 500, 1920, 1080) == 0);

    // Regression: touch, left-up/right-down, physical motion must keep wire order.
    assert(LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_LEFT) == 0);
    assert(LiSendMouseButtonEvent(BUTTON_ACTION_PRESS, BUTTON_RIGHT) == 0);
    assert(LiSendMousePositionEvent(500, 600, 1920, 1080) == 0);
    assert(LiSendMousePositionEvent(510, 610, 1920, 1080) == 0);

    // Even same-source motion must not move a pre-button snapshot past the button.
    assert(LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_RIGHT) == 0);
    assert(LiSendMousePositionEvent(600, 700, 1920, 1080) == 0);

    // Trackpad-to-absolute touch uses the same marker; physical conversion clears it.
    absCurrentPosX = absCurrentPosY = 0.5f;
    assert(LiSendTouchAsMouseMoveEvent(10, 20, 1920, 1080) == 0);
    absCurrentPosX = absCurrentPosY = 0.5f;
    assert(LiSendMouseMoveAsMousePositionEvent(30, 40, 1920, 1080) == 0);

    LbqSignalQueueDrain(&packetQueue);
    assert(PltCreateThread("TestInput", inputSendThreadProc, NULL, &inputSendThread) == 0);
    PltJoinThread(&inputSendThread);
    assert(capturedCount == 11);
    expectPosition(0, false, 110, 210);
    expectPosition(1, true, 220, 320);
    expectPosition(2, false, 300, 400);
    expectPosition(3, true, 400, 500);
    expectButton(4, BUTTON_ACTION_RELEASE, BUTTON_LEFT);
    expectButton(5, BUTTON_ACTION_PRESS, BUTTON_RIGHT);
    expectPosition(6, false, 510, 610);
    expectButton(7, BUTTON_ACTION_RELEASE, BUTTON_RIGHT);
    expectPosition(8, false, 600, 700);
    expectPosition(9, true, 970, 560);
    expectPosition(10, false, 990, 580);

    initialized = false;
    assert(LiSendTouchAsMousePositionEvent(0, 0, 1920, 1080) == -2);
    assert(LiSendTouchAsMouseMoveEvent(0, 0, 1920, 1080) == -2);
    assert(LbqDestroyLinkedBlockingQueue(&packetQueue) == NULL);
    PLINKED_BLOCKING_QUEUE_ENTRY entry = LbqDestroyLinkedBlockingQueue(&packetHolderFreeList);
    while (entry != NULL) {
        PLINKED_BLOCKING_QUEUE_ENTRY next = entry->flink;
        free(entry->data);
        entry = next;
    }
    PltDeleteMutex(&batchedInputMutex);
    // Verify that the actual ANNOUNCE payload opts in only for Sunshine.
    LiInitializeStreamConfiguration(&StreamConfig);
    StreamConfig.width = 1920;
    StreamConfig.height = 1080;
    StreamConfig.fps = 60;
    StreamConfig.bitrate = 10000;
    StreamConfig.packetSize = 1392;
    StreamConfig.streamingRemotely = STREAM_CFG_LOCAL;
    StreamConfig.audioConfiguration = AUDIO_CONFIGURATION_STEREO;
    RemoteAddr.ss_family = AF_INET;
    AppVersionQuad[0] = 7;
    AppVersionQuad[1] = 1;
    AppVersionQuad[2] = 431;
    RtspPortNumber = 48010;
    VideoPortNumber = 47998;
    NegotiatedVideoFormat = VIDEO_FORMAT_H264;
    for (int sunshine = 0; sunshine < 2; ++sunshine) {
        AppVersionQuad[3] = sunshine ? -1 : 0;
        int length = 0;
        char* sdp = getSdpPayloadForStreamConfig(13, &length);
        assert(sdp != NULL && length > 0);
        assert((strstr(sdp, "a=x-ss-input.touchMouseSource:1 \r\n") != NULL) == (sunshine != 0));
        free(sdp);
    }
    puts("Touch mouse source, source/button batch boundaries, wire order and SDP checks passed");
}
