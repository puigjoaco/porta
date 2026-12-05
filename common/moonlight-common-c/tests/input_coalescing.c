#undef NDEBUG
// Capture the real send thread's serialized packets instead of opening a host connection,
// and count every sleep the send thread takes.
#define sendInputPacketOnControlStream captureInputPacket
#define flushInputOnControlStream captureFlush
#define isControlDataInTransit captureInTransit
#define PltSleepMs countedSleepMs
#include "../src/InputStream.c"
#undef PltSleepMs
void PltSleepMs(int ms);
// Platform.h sets NDEBUG for release builds; keep test assertions active.
#undef NDEBUG
#include "../src/TextProtocol.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

typedef struct _CAPTURED_PACKET {
    unsigned char raw[sizeof(PACKET_HOLDER)];
    int length;
    uint8_t channelId;
    uint32_t flags;
    bool moreData;
} CAPTURED_PACKET;

static CAPTURED_PACKET captured[256];
static int capturedCount;
static int sleepCalls;
static int flushCalls;

int captureInputPacket(unsigned char* data, int length, uint8_t channelId, uint32_t flags, bool moreData) {
    assert(capturedCount < 256);
    assert(length > 0 && length <= (int)sizeof(captured[0].raw));
    memcpy(captured[capturedCount].raw, data, (size_t)length);
    captured[capturedCount].length = length;
    captured[capturedCount].channelId = channelId;
    captured[capturedCount].flags = flags;
    captured[capturedCount].moreData = moreData;
    capturedCount++;
    return 0;
}

void captureFlush(void) {
    flushCalls++;
}

bool captureInTransit(void) {
    return false;
}

void countedSleepMs(int ms) {
    sleepCalls++;
    PltSleepMs(ms);
}

static float netfloatToFloat(const netfloat in) {
    float out;
    if (IS_LITTLE_ENDIAN()) {
        memcpy(&out, in, sizeof(out));
    }
    else {
        uint8_t* outb = (uint8_t*)&out;
        outb[0] = in[3];
        outb[1] = in[2];
        outb[2] = in[1];
        outb[3] = in[0];
    }
    return out;
}

static void resetHarness(bool sunshine) {
    capturedCount = 0;
    sleepCalls = 0;
    flushCalls = 0;
    assert(PltCreateMutex(&batchedInputMutex) == 0);
    LbqInitializeLinkedBlockingQueue(&packetQueue, MAX_QUEUED_INPUT_PACKETS);
    LbqInitializeLinkedBlockingQueue(&packetHolderFreeList, MAX_QUEUED_INPUT_PACKETS);
    initialized = true;
    encryptedControlStream = true;
    AppVersionQuad[0] = 7;
    AppVersionQuad[1] = 1;
    AppVersionQuad[2] = 431;
    AppVersionQuad[3] = sunshine ? -1 : 0;
    needsBatchedScroll = APP_VERSION_AT_LEAST(7, 1, 409) && !IS_SUNSHINE();
    batchedScrollDelta = 0;
    SunshineFeatureFlags = sunshine ? LI_FF_PEN_TOUCH_EVENTS : 0;
    Utf8TextBatchVersion = 0;
    memset(&currentRelativeMouseState, 0, sizeof(currentRelativeMouseState));
    currentQueuedAbsoluteMousePacket = NULL;
    memset(currentQueuedTouchPackets, 0, sizeof(currentQueuedTouchPackets));
    freezeQueuedScrollPacketsLocked();
}

// Everything was queued before the send thread starts, as when it is busy sending.
static void drainAndTeardownHarness(void) {
    LbqSignalQueueDrain(&packetQueue);
    assert(PltCreateThread("TestInput", inputSendThreadProc, NULL, &inputSendThread) == 0);
    PltJoinThread(&inputSendThread);
    initialized = false;
    LbqSignalQueueShutdown(&packetHolderFreeList);
    assert(LbqDestroyLinkedBlockingQueue(&packetQueue) == NULL);
    PLINKED_BLOCKING_QUEUE_ENTRY entry = LbqDestroyLinkedBlockingQueue(&packetHolderFreeList);
    while (entry != NULL) {
        PLINKED_BLOCKING_QUEUE_ENTRY next = entry->flink;
        free(entry->data);
        entry = next;
    }
    PltDeleteMutex(&batchedInputMutex);
}

static int16_t scrollAt(int index) {
    return (int16_t)BE16((uint16_t)((const NV_SCROLL_PACKET*)captured[index].raw)->scrollAmt1);
}

static int16_t hscrollAt(int index) {
    return (int16_t)BE16((uint16_t)((const SS_HSCROLL_PACKET*)captured[index].raw)->scrollAmount);
}

static void testBatchingWindowsUnchanged(void) {
    // No longer or new batching windows: mouse and pen keep their 1 ms windows.
    assert(MOUSE_BATCHING_INTERVAL_MS == 1);
    assert(PEN_BATCHING_INTERVAL_MS == 1);
    assert(UDP_PING_INTERVAL_STARTUP_MS == 500);
}

static void testTouchCoalescing(void) {
    resetHarness(true);

    assert(LiSendTouchEvent(LI_TOUCH_EVENT_DOWN, 10, 0.10f, 0.10f, 0.5f, 0.01f, 0.01f, 0) == 0);
    assert(LiSendTouchEvent(LI_TOUCH_EVENT_DOWN, 20, 0.90f, 0.90f, 0.5f, 0.01f, 0.01f, 0) == 0);

    // Interleaved moves for two fingers that are still queued collapse to one move per finger.
    for (int i = 1; i <= 10; i++) {
        float t = (float)i * 0.05f;
        assert(LiSendTouchEvent(LI_TOUCH_EVENT_MOVE, 10, 0.10f + t, 0.10f + t, 0.6f, 0.02f, 0.02f, (uint16_t)i) == 0);
        assert(LiSendTouchEvent(LI_TOUCH_EVENT_MOVE, 20, 0.90f - t, 0.90f - t, 0.7f, 0.03f, 0.03f, (uint16_t)(100 + i)) == 0);
    }

    // UP is never merged and freezes the earlier moves.
    assert(LiSendTouchEvent(LI_TOUCH_EVENT_UP, 10, 0.60f, 0.60f, 0.0f, 0.0f, 0.0f, 10) == 0);

    // Moves after the UP stay after it.
    assert(LiSendTouchEvent(LI_TOUCH_EVENT_MOVE, 20, 0.35f, 0.35f, 0.7f, 0.03f, 0.03f, 111) == 0);
    assert(LiSendTouchEvent(LI_TOUCH_EVENT_MOVE, 20, 0.30f, 0.30f, 0.7f, 0.03f, 0.03f, 112) == 0);

    // Hover and move for the same pointer are never merged into each other.
    assert(LiSendTouchEvent(LI_TOUCH_EVENT_HOVER, 30, 0.50f, 0.50f, 0.1f, 0.0f, 0.0f, 0) == 0);
    assert(LiSendTouchEvent(LI_TOUCH_EVENT_HOVER, 30, 0.55f, 0.55f, 0.1f, 0.0f, 0.0f, 0) == 0);
    assert(LiSendTouchEvent(LI_TOUCH_EVENT_MOVE, 30, 0.56f, 0.56f, 0.4f, 0.0f, 0.0f, 0) == 0);
    assert(LiSendTouchEvent(LI_TOUCH_EVENT_HOVER, 30, 0.57f, 0.57f, 0.1f, 0.0f, 0.0f, 0) == 0);

    assert(LiSendTouchEvent(LI_TOUCH_EVENT_CANCEL, 20, 0.30f, 0.30f, 0.0f, 0.0f, 0.0f, 112) == 0);
    assert(LiSendTouchEvent(LI_TOUCH_EVENT_MOVE, 20, 0.20f, 0.20f, 0.7f, 0.03f, 0.03f, 113) == 0);

    drainAndTeardownHarness();

    const struct {
        uint8_t type;
        uint32_t pointer;
        float x;
        uint32_t flags;
    } expected[] = {
        { LI_TOUCH_EVENT_DOWN, 10, 0.10f, ENET_PACKET_FLAG_RELIABLE },
        { LI_TOUCH_EVENT_DOWN, 20, 0.90f, ENET_PACKET_FLAG_RELIABLE },
        { LI_TOUCH_EVENT_MOVE, 10, 0.60f, 0 },
        { LI_TOUCH_EVENT_MOVE, 20, 0.40f, 0 },
        { LI_TOUCH_EVENT_UP, 10, 0.60f, ENET_PACKET_FLAG_RELIABLE },
        { LI_TOUCH_EVENT_MOVE, 20, 0.30f, 0 },
        { LI_TOUCH_EVENT_HOVER, 30, 0.55f, 0 },
        { LI_TOUCH_EVENT_MOVE, 30, 0.56f, 0 },
        { LI_TOUCH_EVENT_HOVER, 30, 0.57f, 0 },
        { LI_TOUCH_EVENT_CANCEL, 20, 0.30f, ENET_PACKET_FLAG_RELIABLE },
        { LI_TOUCH_EVENT_MOVE, 20, 0.20f, 0 },
    };
    assert(capturedCount == (int)(sizeof(expected) / sizeof(expected[0])));
    for (int i = 0; i < capturedCount; i++) {
        const SS_TOUCH_PACKET* tp = (const SS_TOUCH_PACKET*)captured[i].raw;
        assert(tp->header.magic == LE32(SS_TOUCH_MAGIC));
        assert(captured[i].channelId == CTRL_CHANNEL_TOUCH);
        assert(captured[i].length == (int)sizeof(SS_TOUCH_PACKET));
        assert(tp->eventType == expected[i].type);
        assert(LE32(tp->pointerId) == expected[i].pointer);
        assert(fabsf(netfloatToFloat(tp->x) - expected[i].x) < 1e-4f);
        assert(captured[i].flags == expected[i].flags);
    }
    assert(LE16(((const SS_TOUCH_PACKET*)captured[3].raw)->rotation) == 110);

    // Touch merging adds no wait in the send thread.
    assert(sleepCalls == 0);
}

static void testHighResScrollCoalescing(void) {
    resetHarness(true);

    // Ten queued diagonal steps become one vertical and one horizontal packet.
    for (int i = 0; i < 10; i++) {
        assert(LiSendHighResScrollEvent(12) == 0);
        assert(LiSendHighResHScrollEvent(-8) == 0);
    }

    // Ctrl release must stay between the scrolls around it.
    assert(LiSendKeyboardEvent(0x11, KEY_ACTION_UP, 0) == 0);

    // A sum that would overflow int16 starts a new packet instead of losing scroll.
    assert(LiSendHighResScrollEvent(20000) == 0);
    assert(LiSendHighResScrollEvent(20000) == 0);
    assert(LiSendHighResHScrollEvent(-20000) == 0);
    assert(LiSendHighResHScrollEvent(-20000) == 0);

    assert(LiSendMouseButtonEvent(BUTTON_ACTION_PRESS, BUTTON_LEFT) == 0);

    // Direction changes are summed exactly.
    assert(LiSendHighResScrollEvent(40) == 0);
    assert(LiSendHighResScrollEvent(-95) == 0);
    assert(LiSendHighResHScrollEvent(-30) == 0);
    assert(LiSendHighResHScrollEvent(75) == 0);

    // Motion, text and touch are boundaries too.
    assert(LiSendMouseMoveEvent(3, 4) == 0);
    assert(LiSendHighResScrollEvent(7) == 0);
    assert(LiSendUtf8TextEvent("a", 1) == 0);
    assert(LiSendHighResScrollEvent(9) == 0);
    assert(LiSendTouchEvent(LI_TOUCH_EVENT_DOWN, 1, 0.5f, 0.5f, 0.5f, 0.0f, 0.0f, 0) == 0);
    assert(LiSendHighResScrollEvent(11) == 0);

    // Deltas that cancel out send nothing.
    assert(LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_LEFT) == 0);
    assert(LiSendHighResScrollEvent(50) == 0);
    assert(LiSendHighResScrollEvent(-50) == 0);
    assert(LiSendHighResHScrollEvent(-25) == 0);
    assert(LiSendHighResHScrollEvent(25) == 0);

    drainAndTeardownHarness();

    int i = 0;
    assert(captured[i].flags == ENET_PACKET_FLAG_RELIABLE && captured[i].channelId == CTRL_CHANNEL_MOUSE);
    assert(((const NV_SCROLL_PACKET*)captured[i].raw)->header.magic == LE32(SCROLL_MAGIC_GEN5));
    assert(scrollAt(i) == 120);
    assert(((const NV_SCROLL_PACKET*)captured[i].raw)->scrollAmt2 == ((const NV_SCROLL_PACKET*)captured[i].raw)->scrollAmt1);
    i++;
    assert(((const SS_HSCROLL_PACKET*)captured[i].raw)->header.magic == LE32(SS_HSCROLL_MAGIC));
    assert(hscrollAt(i++) == -80);
    assert(((const NV_KEYBOARD_PACKET*)captured[i++].raw)->header.magic == LE32(KEY_UP_EVENT_MAGIC));
    assert(scrollAt(i++) == 20000);
    assert(scrollAt(i++) == 20000);
    assert(hscrollAt(i++) == -20000);
    assert(hscrollAt(i++) == -20000);
    assert(((const NV_MOUSE_BUTTON_PACKET*)captured[i++].raw)->header.magic == LE32(MOUSE_BUTTON_DOWN_EVENT_MAGIC_GEN5));
    assert(scrollAt(i++) == -55);
    assert(hscrollAt(i++) == 45);
    assert(((const NV_REL_MOUSE_MOVE_PACKET*)captured[i++].raw)->header.magic == LE32(MOUSE_MOVE_REL_MAGIC_GEN5));
    assert(scrollAt(i++) == 7);
    assert(((const NV_UNICODE_PACKET*)captured[i++].raw)->header.magic == LE32(UTF8_TEXT_EVENT_MAGIC));
    assert(scrollAt(i++) == 9);
    assert(((const SS_TOUCH_PACKET*)captured[i++].raw)->header.magic == LE32(SS_TOUCH_MAGIC));
    assert(scrollAt(i++) == 11);
    assert(((const NV_MOUSE_BUTTON_PACKET*)captured[i++].raw)->header.magic == LE32(MOUSE_BUTTON_UP_EVENT_MAGIC_GEN5));
    assert(capturedCount == i);

    // The last packet sent before the two cancelled scrolls was held back for them; the send
    // thread must flush it when it drops them.
    assert(captured[capturedCount - 1].moreData);
    assert(flushCalls >= 2);

    // GFE keeps its WHEEL_DELTA batching and never merges.
    resetHarness(false);
    assert(needsBatchedScroll);
    assert(LiSendHighResScrollEvent(60) == 0);
    assert(LiSendHighResScrollEvent(60) == 0);
    assert(LiSendHighResScrollEvent(120) == 0);
    assert(LiSendHighResHScrollEvent(120) == LI_ERR_UNSUPPORTED);
    drainAndTeardownHarness();
    assert(capturedCount == 2);
    assert(scrollAt(0) == LI_WHEEL_DELTA);
    assert(scrollAt(1) == LI_WHEEL_DELTA);
}

static void testScrollMergeAddsNoWait(void) {
    // With the send thread running and idle, each scroll goes out on its own, right away.
    resetHarness(true);
    assert(PltCreateThread("TestInput", inputSendThreadProc, NULL, &inputSendThread) == 0);
    for (int i = 0; i < 3; i++) {
        uint64_t start = PltGetMillis();
        assert(LiSendHighResScrollEvent(30) == 0);
        while (capturedCount < i + 1 && PltGetMillis() - start < 1000) {
            PltSleepMs(1);
        }
        assert(capturedCount == i + 1);
        assert(scrollAt(i) == 30);
    }
    LbqSignalQueueDrain(&packetQueue);
    PltJoinThread(&inputSendThread);
    initialized = false;
    LbqSignalQueueShutdown(&packetHolderFreeList);
    LbqDestroyLinkedBlockingQueue(&packetQueue);
    PLINKED_BLOCKING_QUEUE_ENTRY entry = LbqDestroyLinkedBlockingQueue(&packetHolderFreeList);
    while (entry != NULL) {
        PLINKED_BLOCKING_QUEUE_ENTRY next = entry->flink;
        free(entry->data);
        entry = next;
    }
    PltDeleteMutex(&batchedInputMutex);
}

static void testTouchMovesNeverCrossOtherInput(void) {
    resetHarness(true);

    // MOVE(A), Ctrl-down, MOVE(B), scroll, MOVE(C): the later moves stay after the key and
    // the scroll instead of being merged into the earlier queued move.
    assert(LiSendTouchEvent(LI_TOUCH_EVENT_DOWN, 10, 0.10f, 0.10f, 0.5f, 0.01f, 0.01f, 0) == 0);
    assert(LiSendTouchEvent(LI_TOUCH_EVENT_MOVE, 10, 0.20f, 0.20f, 0.5f, 0.01f, 0.01f, 0) == 0);
    assert(LiSendKeyboardEvent(0xA2, KEY_ACTION_DOWN, 0) == 0);
    assert(LiSendTouchEvent(LI_TOUCH_EVENT_MOVE, 10, 0.30f, 0.30f, 0.5f, 0.01f, 0.01f, 0) == 0);
    assert(LiSendHighResScrollEvent(12) == 0);
    assert(LiSendTouchEvent(LI_TOUCH_EVENT_MOVE, 10, 0.40f, 0.40f, 0.5f, 0.01f, 0.01f, 0) == 0);
    assert(LiSendHighResHScrollEvent(12) == 0);
    assert(LiSendTouchEvent(LI_TOUCH_EVENT_MOVE, 10, 0.50f, 0.50f, 0.5f, 0.01f, 0.01f, 0) == 0);

    drainAndTeardownHarness();

    assert(capturedCount == 8);
    const float moveX[] = { 0.10f, 0.20f, -1.0f, 0.30f, -1.0f, 0.40f, -1.0f, 0.50f };
    for (int i = 0; i < capturedCount; i++) {
        const SS_TOUCH_PACKET* tp = (const SS_TOUCH_PACKET*)captured[i].raw;
        if (moveX[i] < 0) {
            assert(tp->header.magic != LE32(SS_TOUCH_MAGIC));
        }
        else {
            assert(tp->header.magic == LE32(SS_TOUCH_MAGIC));
            assert(fabsf(netfloatToFloat(tp->x) - moveX[i]) < 1e-4f);
        }
    }
    assert(captured[2].channelId == CTRL_CHANNEL_KEYBOARD);
    assert(scrollAt(4) == 12);
    assert(hscrollAt(6) == 12);
}

static void sendText(bool sunshine, uint32_t batchVersion, const char* text) {
    resetHarness(sunshine);
    Utf8TextBatchVersion = batchVersion;
    assert(LiSendUtf8TextEvent(text, (unsigned int)strlen(text)) == 0);
    drainAndTeardownHarness();
}

static void expectText(const char* text) {
    char reassembled[128];
    unsigned int reassembledLength = 0;
    for (int i = 0; i < capturedCount; i++) {
        const NV_UNICODE_PACKET* up = (const NV_UNICODE_PACKET*)captured[i].raw;
        int textLength = (int)(BE32(up->header.size) - sizeof(uint32_t));
        assert(up->header.magic == LE32(UTF8_TEXT_EVENT_MAGIC));
        assert(captured[i].channelId == CTRL_CHANNEL_UTF8);
        assert(captured[i].flags == ENET_PACKET_FLAG_RELIABLE);
        assert(textLength >= 1 && textLength <= UTF8_TEXT_EVENT_MAX_COUNT);
        assert(captured[i].length == (int)(sizeof(NV_INPUT_HEADER) + (size_t)textLength));
        // A code point never straddles a packet.
        assert(utf8CodePointLength((uint8_t)up->text[0]) != 0);
        memcpy(reassembled + reassembledLength, up->text, (size_t)textLength);
        reassembledLength += (unsigned int)textLength;
        // Only the last packet may skip the flush.
        assert(captured[i].moreData == (i + 1 < capturedCount));
    }
    assert(reassembledLength == strlen(text));
    assert(memcmp(reassembled, text, reassembledLength) == 0);
}

static void testUtf8Batching(void) {
    // 30 ASCII + U+1F600 (4 bytes) + é (2) + € (3) + 27 ASCII = 66 bytes, 60 code points.
    const char* mixedText =
        "012345678901234567890123456789"
        "\xF0\x9F\x98\x80"
        "\xC3\xA9"
        "\xE2\x82\xAC"
        "abcdefghijklmnopqrstuvwxyz!";
    assert(strlen(mixedText) == 66);

    // Host advertised batching: 30 (the emoji does not fit), then 32, then 4 bytes.
    sendText(true, 1, mixedText);
    assert(capturedCount == 3);
    expectText(mixedText);
    assert(BE32(((const NV_UNICODE_PACKET*)captured[0].raw)->header.size) == sizeof(uint32_t) + 30);
    assert(BE32(((const NV_UNICODE_PACKET*)captured[1].raw)->header.size) == sizeof(uint32_t) + 32);
    assert(BE32(((const NV_UNICODE_PACKET*)captured[2].raw)->header.size) == sizeof(uint32_t) + 4);

    // Old host without the SDP line: one code point per packet, exactly as before.
    sendText(true, 0, mixedText);
    assert(capturedCount == 60);
    expectText(mixedText);

    // GFE never batches, even if something advertised it.
    sendText(false, 1, mixedText);
    assert(capturedCount == 60);
    expectText(mixedText);

    // A trailing multi-byte code point is flushed immediately (was held back before).
    sendText(true, 0, "\xC3\xA9");
    assert(capturedCount == 1);
    assert(!captured[0].moreData);

    // Invalid and truncated input stop at the bad byte without sending a fragment.
    sendText(true, 1, "ab\xFF" "cd");
    assert(capturedCount == 1);
    assert(BE32(((const NV_UNICODE_PACKET*)captured[0].raw)->header.size) == sizeof(uint32_t) + 2);
    // A code point a host may reject goes alone, so a rejection drops only that code point.
    sendText(true, 1, "before\fafter");
    assert(capturedCount == 3);
    expectText("before\fafter");
    assert(BE32(((const NV_UNICODE_PACKET*)captured[1].raw)->header.size) == sizeof(uint32_t) + 1);
    sendText(true, 1, "a\r\n\tb");
    assert(capturedCount == 1);
    sendText(true, 1, "a\xC3(b");
    assert(capturedCount == 3);
    expectText("a\xC3(b");
    sendText(true, 1, "a\xED\xA0\x80" "b");
    assert(capturedCount == 3);

    sendText(true, 1, "ab\xE2\x82");
    assert(capturedCount == 1);
    assert(BE32(((const NV_UNICODE_PACKET*)captured[0].raw)->header.size) == sizeof(uint32_t) + 2);
}

static void testUtf8BatchNegotiation(void) {
    assert(utf8TextBatchVersionFromSdp("v=0\r\na=x-ss-utf8-text.batch:1\r\n") == 1);
    assert(utf8TextBatchVersionFromSdp("a=x-ss-utf8-text.batch:1") == 1);
    const char* bad[] = { "a=x-ss-utf8-text.batch:2", "a=x-ss-utf8-text.batch:10", "a=x-ss-utf8-text.batch:1x",
                          "a=other:x-ss-utf8-text.batch:1", "", "v=0\r\na=x-ss-resize.version:1\r\n" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        assert(utf8TextBatchVersionFromSdp(bad[i]) == 0);
    }
    assert(utf8TextBatchVersionFromSdp(NULL) == 0);
}

int main(void) {
    testBatchingWindowsUnchanged();
    testTouchCoalescing();
    testHighResScrollCoalescing();
    testScrollMergeAddsNoWait();
    testTouchMovesNeverCrossOtherInput();
    testUtf8Batching();
    testUtf8BatchNegotiation();
    puts("Input coalescing and UTF-8 batching tests passed");
    return 0;
}
