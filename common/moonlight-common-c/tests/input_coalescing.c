#undef NDEBUG
// Capture the real send thread's serialized packets instead of opening a host connection.
#define sendInputPacketOnControlStream captureInputPacket
#define flushInputOnControlStream captureFlush
#define isControlDataInTransit captureInTransit
#include "../src/InputStream.c"
// Platform.h sets NDEBUG for release builds; keep test assertions active.
#undef NDEBUG
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

// Wire overhead for an encrypted reliable ENet control packet over IPv4/UDP:
// 20B IP + 8B UDP + 12B ENet hdr + 12B reliable cmd + 8B enc hdr + 16B GCM tag + 4B V2 hdr + 30B ACK = 110B
// (or 80B one-way without ACK; with 8B periodic ping payload = 114B round-trip including ACK).
#define ENET_ENCRYPTED_INPUT_OVERHEAD_BYTES 80
#define ENET_PERIODIC_PING_WIRE_BYTES 114
#define UDP_MEDIA_PING_WIRE_BYTES (28 + (int)sizeof(SS_PING))

typedef struct _CAPTURED_PACKET {
    unsigned char raw[sizeof(PACKET_HOLDER)];
    int length;
    uint8_t channelId;
    uint32_t flags;
    bool moreData;
} CAPTURED_PACKET;

static CAPTURED_PACKET captured[256];
static int capturedCount;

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

void captureFlush(void) {}

bool captureInTransit(void) {
    return false;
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
    memset(&currentRelativeMouseState, 0, sizeof(currentRelativeMouseState));
    currentQueuedAbsoluteMousePacket = NULL;
    memset(currentQueuedTouchPackets, 0, sizeof(currentQueuedTouchPackets));
    currentQueuedVScrollPacket = NULL;
    currentQueuedHScrollPacket = NULL;
    queuedUrgentCount = 0;
}

static void drainAndTeardownHarness(void) {
    LbqSignalQueueDrain(&packetQueue);
    assert(PltCreateThread("TestInput", inputSendThreadProc, NULL, &inputSendThread) == 0);
    PltJoinThread(&inputSendThread);
    initialized = false;
    assert(queuedUrgentCount == 0);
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

static void testTouchCoalescing(int* outUnbatchedBytes, int* outBatchedBytes) {
    resetHarness(true);

    // 2-finger gesture: DOWN p0, DOWN p1, interleaved MOVE bursts, UP p0, MOVE burst p1, HOVER p2, UP p1
    int totalInputCalls = 0;
    assert(LiSendTouchEvent(LI_TOUCH_EVENT_DOWN, 10, 0.10f, 0.10f, 0.5f, 0.01f, 0.01f, 0) == 0); totalInputCalls++;
    assert(LiSendTouchEvent(LI_TOUCH_EVENT_DOWN, 20, 0.90f, 0.90f, 0.5f, 0.01f, 0.01f, 0) == 0); totalInputCalls++;

    // 10 interleaved moves per finger (20 calls total -> should coalesce to 2 packets!)
    for (int i = 1; i <= 10; i++) {
        float t = (float)i * 0.05f;
        assert(LiSendTouchEvent(LI_TOUCH_EVENT_MOVE, 10, 0.10f + t, 0.10f + t, 0.6f, 0.02f, 0.02f, (uint16_t)i) == 0);
        assert(LiSendTouchEvent(LI_TOUCH_EVENT_MOVE, 20, 0.90f - t, 0.90f - t, 0.7f, 0.03f, 0.03f, (uint16_t)(100 + i)) == 0);
        totalInputCalls += 2;
    }

    // UP for p0 must freeze earlier moves and never be coalesced
    assert(LiSendTouchEvent(LI_TOUCH_EVENT_UP, 10, 0.60f, 0.60f, 0.0f, 0.0f, 0.0f, 10) == 0); totalInputCalls++;

    // Post-UP moves for p1 must remain AFTER UP p0 and coalesce among themselves
    assert(LiSendTouchEvent(LI_TOUCH_EVENT_MOVE, 20, 0.35f, 0.35f, 0.7f, 0.03f, 0.03f, 111) == 0); totalInputCalls++;
    assert(LiSendTouchEvent(LI_TOUCH_EVENT_MOVE, 20, 0.30f, 0.30f, 0.7f, 0.03f, 0.03f, 112) == 0); totalInputCalls++;

    // Hover events on a distinct pointerId coalesce independently without merging across HOVER->MOVE
    assert(LiSendTouchEvent(LI_TOUCH_EVENT_HOVER, 30, 0.50f, 0.50f, 0.1f, 0.0f, 0.0f, 0) == 0); totalInputCalls++;
    assert(LiSendTouchEvent(LI_TOUCH_EVENT_HOVER, 30, 0.55f, 0.55f, 0.1f, 0.0f, 0.0f, 0) == 0); totalInputCalls++;

    // CANCEL for p1 freezes prior events and is never coalesced
    assert(LiSendTouchEvent(LI_TOUCH_EVENT_CANCEL, 20, 0.30f, 0.30f, 0.0f, 0.0f, 0.0f, 112) == 0); totalInputCalls++;

    drainAndTeardownHarness();

    // Expected exact wire sequence:
    // 0: DOWN p10
    // 1: DOWN p20
    // 2: MOVE p10 (final pre-UP pos 0.60, 0.60, rot 10)
    // 3: MOVE p20 (final pre-UP pos 0.40, 0.40, rot 110)
    // 4: UP   p10
    // 5: MOVE p20 (final post-UP pos 0.30, 0.30, rot 112)
    // 6: HOVER p30 (final hover pos 0.55, 0.55)
    // 7: CANCEL p20
    assert(capturedCount == 8);

    const SS_TOUCH_PACKET* p0 = (const SS_TOUCH_PACKET*)captured[0].raw;
    const SS_TOUCH_PACKET* p1 = (const SS_TOUCH_PACKET*)captured[1].raw;
    const SS_TOUCH_PACKET* p2 = (const SS_TOUCH_PACKET*)captured[2].raw;
    const SS_TOUCH_PACKET* p3 = (const SS_TOUCH_PACKET*)captured[3].raw;
    const SS_TOUCH_PACKET* p4 = (const SS_TOUCH_PACKET*)captured[4].raw;
    const SS_TOUCH_PACKET* p5 = (const SS_TOUCH_PACKET*)captured[5].raw;
    const SS_TOUCH_PACKET* p6 = (const SS_TOUCH_PACKET*)captured[6].raw;
    const SS_TOUCH_PACKET* p7 = (const SS_TOUCH_PACKET*)captured[7].raw;

    for (int i = 0; i < capturedCount; i++) {
        const SS_TOUCH_PACKET* tp = (const SS_TOUCH_PACKET*)captured[i].raw;
        assert(tp->header.magic == LE32(SS_TOUCH_MAGIC));
        assert(captured[i].channelId == CTRL_CHANNEL_TOUCH);
        assert(captured[i].length == (int)sizeof(SS_TOUCH_PACKET));
    }

    assert(p0->eventType == LI_TOUCH_EVENT_DOWN && LE32(p0->pointerId) == 10);
    assert(captured[0].flags == ENET_PACKET_FLAG_RELIABLE);

    assert(p1->eventType == LI_TOUCH_EVENT_DOWN && LE32(p1->pointerId) == 20);
    assert(captured[1].flags == ENET_PACKET_FLAG_RELIABLE);

    assert(p2->eventType == LI_TOUCH_EVENT_MOVE && LE32(p2->pointerId) == 10);
    assert(fabsf(netfloatToFloat(p2->x) - 0.60f) < 1e-4f);
    assert(fabsf(netfloatToFloat(p2->y) - 0.60f) < 1e-4f);
    assert(LE16(p2->rotation) == 10);
    assert(captured[2].flags == 0);

    assert(p3->eventType == LI_TOUCH_EVENT_MOVE && LE32(p3->pointerId) == 20);
    assert(fabsf(netfloatToFloat(p3->x) - 0.40f) < 1e-4f);
    assert(fabsf(netfloatToFloat(p3->y) - 0.40f) < 1e-4f);
    assert(LE16(p3->rotation) == 110);
    assert(captured[3].flags == 0);

    assert(p4->eventType == LI_TOUCH_EVENT_UP && LE32(p4->pointerId) == 10);
    assert(captured[4].flags == ENET_PACKET_FLAG_RELIABLE);

    assert(p5->eventType == LI_TOUCH_EVENT_MOVE && LE32(p5->pointerId) == 20);
    assert(fabsf(netfloatToFloat(p5->x) - 0.30f) < 1e-4f);
    assert(LE16(p5->rotation) == 112);

    assert(p6->eventType == LI_TOUCH_EVENT_HOVER && LE32(p6->pointerId) == 30);
    assert(fabsf(netfloatToFloat(p6->x) - 0.55f) < 1e-4f);

    assert(p7->eventType == LI_TOUCH_EVENT_CANCEL && LE32(p7->pointerId) == 20);
    assert(captured[7].flags == ENET_PACKET_FLAG_RELIABLE);

    *outUnbatchedBytes = totalInputCalls * (ENET_ENCRYPTED_INPUT_OVERHEAD_BYTES + (int)sizeof(SS_TOUCH_PACKET));
    *outBatchedBytes = capturedCount * (ENET_ENCRYPTED_INPUT_OVERHEAD_BYTES + (int)sizeof(SS_TOUCH_PACKET));
}

static void testHighResScrollCoalescing(int* outUnbatchedBytes, int* outBatchedBytes) {
    // 1. Coalescing + diagonal VScroll/HScroll interleaving + keyboard boundary
    resetHarness(true);
    int totalScrollCalls = 0;

    // 10 diagonal scroll increments (20 calls -> 2 packets!)
    for (int i = 0; i < 10; i++) {
        assert(LiSendHighResScrollEvent(12) == 0);
        assert(LiSendHighResHScrollEvent(-8) == 0);
        totalScrollCalls += 2;
    }

    // Keyboard event creates an ordering boundary (e.g. Ctrl released after zoom)
    assert(LiSendKeyboardEvent(0x11, KEY_ACTION_UP, 0) == 0);

    // Positive saturation clamping to INT16_MAX
    assert(LiSendHighResScrollEvent(20000) == 0);
    assert(LiSendHighResScrollEvent(20000) == 0);

    // Negative saturation clamping to INT16_MIN on HScroll
    assert(LiSendHighResHScrollEvent(-20000) == 0);
    assert(LiSendHighResHScrollEvent(-20000) == 0);

    // Mouse button boundary
    assert(LiSendMouseButtonEvent(BUTTON_ACTION_PRESS, BUTTON_LEFT) == 0);

    // Sign change: +40 then -95 -> -55
    assert(LiSendHighResScrollEvent(40) == 0);
    assert(LiSendHighResScrollEvent(-95) == 0);

    // Sign change on HScroll: -30 then +75 -> +45
    assert(LiSendHighResHScrollEvent(-30) == 0);
    assert(LiSendHighResHScrollEvent(75) == 0);

    // Mouse button release boundary
    assert(LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_LEFT) == 0);

    // Exact cancellation: +50 then -50 -> net 0 -> skipped completely!
    assert(LiSendHighResScrollEvent(50) == 0);
    assert(LiSendHighResScrollEvent(-50) == 0);
    assert(LiSendHighResHScrollEvent(-25) == 0);
    assert(LiSendHighResHScrollEvent(25) == 0);

    drainAndTeardownHarness();

    // Expected packets:
    // 0: VScroll +120
    // 1: HScroll -80
    // 2: KeyUp 0x11
    // 3: VScroll INT16_MAX (32767)
    // 4: HScroll INT16_MIN (-32768)
    // 5: MouseButton DOWN
    // 6: VScroll -55
    // 7: HScroll +45
    // 8: MouseButton UP
    // (cancelled 0-delta VScroll & HScroll omitted!)
    assert(capturedCount == 9);

    const NV_SCROLL_PACKET* s0 = (const NV_SCROLL_PACKET*)captured[0].raw;
    assert(s0->header.magic == LE32(SCROLL_MAGIC_GEN5));
    assert((int16_t)BE16((uint16_t)s0->scrollAmt1) == 120);
    assert((int16_t)BE16((uint16_t)s0->scrollAmt2) == 120);

    const SS_HSCROLL_PACKET* h1 = (const SS_HSCROLL_PACKET*)captured[1].raw;
    assert(h1->header.magic == LE32(SS_HSCROLL_MAGIC));
    assert((int16_t)BE16((uint16_t)h1->scrollAmount) == -80);

    const NV_KEYBOARD_PACKET* k2 = (const NV_KEYBOARD_PACKET*)captured[2].raw;
    assert(k2->header.magic == LE32(KEY_UP_EVENT_MAGIC));

    const NV_SCROLL_PACKET* s3 = (const NV_SCROLL_PACKET*)captured[3].raw;
    assert(s3->header.magic == LE32(SCROLL_MAGIC_GEN5));
    assert((int16_t)BE16((uint16_t)s3->scrollAmt1) == INT16_MAX);
    assert((int16_t)BE16((uint16_t)s3->scrollAmt2) == INT16_MAX);

    const SS_HSCROLL_PACKET* h4 = (const SS_HSCROLL_PACKET*)captured[4].raw;
    assert(h4->header.magic == LE32(SS_HSCROLL_MAGIC));
    assert((int16_t)BE16((uint16_t)h4->scrollAmount) == INT16_MIN);

    const NV_MOUSE_BUTTON_PACKET* b5 = (const NV_MOUSE_BUTTON_PACKET*)captured[5].raw;
    assert(b5->header.magic == LE32(MOUSE_BUTTON_DOWN_EVENT_MAGIC_GEN5));

    const NV_SCROLL_PACKET* s6 = (const NV_SCROLL_PACKET*)captured[6].raw;
    assert(s6->header.magic == LE32(SCROLL_MAGIC_GEN5));
    assert((int16_t)BE16((uint16_t)s6->scrollAmt1) == -55);
    assert((int16_t)BE16((uint16_t)s6->scrollAmt2) == -55);

    const SS_HSCROLL_PACKET* h7 = (const SS_HSCROLL_PACKET*)captured[7].raw;
    assert(h7->header.magic == LE32(SS_HSCROLL_MAGIC));
    assert((int16_t)BE16((uint16_t)h7->scrollAmount) == 45);

    const NV_MOUSE_BUTTON_PACKET* b8 = (const NV_MOUSE_BUTTON_PACKET*)captured[8].raw;
    assert(b8->header.magic == LE32(MOUSE_BUTTON_UP_EVENT_MAGIC_GEN5));

    // Verify wire bytes for the 20-call diagonal scroll burst (10 VScroll + 10 HScroll -> 1 VScroll + 1 HScroll)
    *outUnbatchedBytes = 10 * (ENET_ENCRYPTED_INPUT_OVERHEAD_BYTES + (int)sizeof(NV_SCROLL_PACKET)) +
                         10 * (ENET_ENCRYPTED_INPUT_OVERHEAD_BYTES + (int)sizeof(SS_HSCROLL_PACKET));
    *outBatchedBytes = 1 * (ENET_ENCRYPTED_INPUT_OVERHEAD_BYTES + (int)sizeof(NV_SCROLL_PACKET)) +
                       1 * (ENET_ENCRYPTED_INPUT_OVERHEAD_BYTES + (int)sizeof(SS_HSCROLL_PACKET));
    (void)totalScrollCalls;

    // 2. Verify non-Sunshine GFE retains WHEEL_DELTA batching behavior
    resetHarness(false);
    assert(needsBatchedScroll);
    assert(LiSendHighResScrollEvent(60) == 0);
    assert(LiSendHighResScrollEvent(60) == 0);
    assert(LiSendHighResScrollEvent(120) == 0);
    assert(LiSendHighResHScrollEvent(120) == LI_ERR_UNSUPPORTED);
    drainAndTeardownHarness();

    assert(capturedCount == 2);
    assert((int16_t)BE16((uint16_t)((const NV_SCROLL_PACKET*)captured[0].raw)->scrollAmt1) == LI_WHEEL_DELTA);
    assert((int16_t)BE16((uint16_t)((const NV_SCROLL_PACKET*)captured[1].raw)->scrollAmt1) == LI_WHEEL_DELTA);
}

static void testUtf8Batching(int* outUnbatchedBytes, int* outBatchedBytes) {
    // 30 ASCII bytes + 4-byte emoji (U+1F600 = F0 9F 98 80) + 2-byte char (é = C3 A9) +
    // 3-byte char (€ = E2 82 AC) + 27 ASCII bytes = 66 bytes total, 60 code points.
    // Chunk 1: 30 ASCII bytes (next emoji is 4 bytes -> 34 > 32, so MUST NOT split emoji!)
    // Chunk 2: emoji (4) + é (2) + € (3) + 23 ASCII bytes = 32 bytes
    // Chunk 3: remaining 4 ASCII bytes = 4 bytes
    const char* mixedText =
        "012345678901234567890123456789"
        "\xF0\x9F\x98\x80"
        "\xC3\xA9"
        "\xE2\x82\xAC"
        "abcdefghijklmnopqrstuvwxyz!";
    unsigned int totalLen = (unsigned int)strlen(mixedText);
    assert(totalLen == 66);

    // Sunshine mode: batched up to 32 bytes without splitting multi-byte sequences
    resetHarness(true);
    assert(LiSendUtf8TextEvent(mixedText, totalLen) == 0);
    drainAndTeardownHarness();

    assert(capturedCount == 3);

    char reassembled[128];
    unsigned int reassembledLen = 0;
    int expectedChunkLens[3] = { 30, 32, 4 };
    int batchedBytes = 0;

    for (int i = 0; i < capturedCount; i++) {
        const NV_UNICODE_PACKET* up = (const NV_UNICODE_PACKET*)captured[i].raw;
        assert(up->header.magic == LE32(UTF8_TEXT_EVENT_MAGIC));
        assert(captured[i].channelId == CTRL_CHANNEL_UTF8);
        assert(captured[i].flags == ENET_PACKET_FLAG_RELIABLE);

        int textLen = (int)(BE32(up->header.size) - sizeof(uint32_t));
        assert(textLen == expectedChunkLens[i]);
        assert(textLen <= UTF8_TEXT_EVENT_MAX_COUNT);
        assert(captured[i].length == (int)(sizeof(NV_INPUT_HEADER) + (size_t)textLen));

        memcpy(reassembled + reassembledLen, up->text, (size_t)textLen);
        reassembledLen += (unsigned int)textLen;
        batchedBytes += ENET_ENCRYPTED_INPUT_OVERHEAD_BYTES + captured[i].length;
    }

    assert(reassembledLen == totalLen);
    assert(memcmp(reassembled, mixedText, totalLen) == 0);

    // GFE mode (!IS_SUNSHINE()): 1 code point per packet (60 packets)
    resetHarness(false);
    assert(LiSendUtf8TextEvent(mixedText, totalLen) == 0);
    drainAndTeardownHarness();

    assert(capturedCount == 60);
    int unbatchedBytes = 0;
    reassembledLen = 0;
    for (int i = 0; i < capturedCount; i++) {
        const NV_UNICODE_PACKET* up = (const NV_UNICODE_PACKET*)captured[i].raw;
        int textLen = (int)(BE32(up->header.size) - sizeof(uint32_t));
        assert(textLen >= 1 && textLen <= 4);
        memcpy(reassembled + reassembledLen, up->text, (size_t)textLen);
        reassembledLen += (unsigned int)textLen;
        unbatchedBytes += ENET_ENCRYPTED_INPUT_OVERHEAD_BYTES + captured[i].length;
    }
    assert(reassembledLen == totalLen);
    assert(memcmp(reassembled, mixedText, totalLen) == 0);

    *outUnbatchedBytes = unbatchedBytes;
    *outBatchedBytes = batchedBytes;
}

static void testMouseBatchingAndUrgentFlush(void) {
    assert(MOUSE_BATCHING_INTERVAL_MS == 4);

    // Verify 1000 Hz mouse moves coalesce when queued, and a button click wakes/flushes immediately
    resetHarness(true);
    assert(PltCreateThread("TestMouse", inputSendThreadProc, NULL, &inputSendThread) == 0);

    // First move sends immediately and arms the 4 ms mouse batching window
    assert(LiSendMouseMoveEvent(1, 0) == 0);
    PltSleepMs(1);

    // Second move enters batch window, then button click arrives immediately and must abort the wait
    uint64_t tStart = PltGetMillis();
    assert(LiSendMouseMoveEvent(5, -3) == 0);
    assert(LiSendMouseButtonEvent(BUTTON_ACTION_PRESS, BUTTON_LEFT) == 0);

    // Wait for both to be captured
    while (capturedCount < 3 && (PltGetMillis() - tStart) < 100) {
        PltSleepMs(1);
    }
    uint64_t clickFlushLatencyMs = PltGetMillis() - tStart;
    assert(capturedCount == 3);
    assert(clickFlushLatencyMs < 50); // Sanity bound under load; urgent wake avoids full sleep

    LbqSignalQueueDrain(&packetQueue);
    PltJoinThread(&inputSendThread);

    const NV_REL_MOUSE_MOVE_PACKET* m0 = (const NV_REL_MOUSE_MOVE_PACKET*)captured[0].raw;
    const NV_REL_MOUSE_MOVE_PACKET* m1 = (const NV_REL_MOUSE_MOVE_PACKET*)captured[1].raw;
    const NV_MOUSE_BUTTON_PACKET* b2 = (const NV_MOUSE_BUTTON_PACKET*)captured[2].raw;
    assert(m0->header.magic == LE32(MOUSE_MOVE_REL_MAGIC_GEN5));
    assert((int16_t)BE16((uint16_t)m0->deltaX) == 1);
    assert(m1->header.magic == LE32(MOUSE_MOVE_REL_MAGIC_GEN5));
    assert((int16_t)BE16((uint16_t)m1->deltaX) == 5 && (int16_t)BE16((uint16_t)m1->deltaY) == -3);
    assert(b2->header.magic == LE32(MOUSE_BUTTON_DOWN_EVENT_MAGIC_GEN5));

    initialized = false;
    assert(queuedUrgentCount == 0);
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

static void testPeriodicPingThrottling(int* outLegacyIdleBps, int* outSunshineIdleBps, int* outSunshineActiveBps) {
    assert(PERIODIC_PING_INTERVAL_MS == 100);
    assert(SUNSHINE_PERIODIC_PING_INTERVAL_MS == 500);
    assert(SUNSHINE_PING_ACTIVITY_SUPPRESS_MS == 400);
    assert(UDP_PING_INTERVAL_STARTUP_MS == 500);
    assert(UDP_PING_INTERVAL_ESTABLISHED_MS == 10000);

    // 1. Non-Sunshine (GFE): sends at 100 ms cadence even when active
    int gfePingsIn10s = 0;
    bool hasPing = false;
    uint64_t lastPingMs = 0;
    for (uint64_t t = 0; t < 10000; t += 100) {
        if (shouldSendControlPeriodicPing(t, hasPing, lastPingMs, true, t, false)) {
            gfePingsIn10s++;
            hasPing = true;
            lastPingMs = t;
        }
    }
    assert(gfePingsIn10s == 100); // 10 Hz

    // 2. Sunshine idle (no other control traffic for 10 seconds): 500 ms cadence = 2 Hz
    int sunshineIdlePingsIn10s = 0;
    hasPing = false;
    lastPingMs = 0;
    bool hasCtrl = false;
    uint64_t lastCtrlMs = 0;
    for (uint64_t t = 0; t < 10000; t += 100) {
        if (shouldSendControlPeriodicPing(t, hasPing, lastPingMs, hasCtrl, lastCtrlMs, true)) {
            sunshineIdlePingsIn10s++;
            hasPing = true;
            lastPingMs = t;
            hasCtrl = true;
            lastCtrlMs = t;
        }
    }
    assert(sunshineIdlePingsIn10s == 20); // 2 Hz (80% reduction!)

    // 3. Sunshine active (input packet every 100 ms): 0 pings in 10 seconds (100% suppressed!)
    int sunshineActivePingsIn10s = 0;
    hasPing = false;
    lastPingMs = 0;
    for (uint64_t t = 0; t < 10000; t += 100) {
        uint64_t recentInputMs = t;
        if (shouldSendControlPeriodicPing(t, hasPing, lastPingMs, true, recentInputMs, true)) {
            sunshineActivePingsIn10s++;
            hasPing = true;
            lastPingMs = t;
        }
    }
    assert(sunshineActivePingsIn10s == 0);

    // 4. Activity stops at t=200 ms -> suppressed at t=300, 400, 500 (<400 ms), fires at t=600 (400 ms elapsed)
    assert(!shouldSendControlPeriodicPing(300, true, 0, true, 200, true));
    assert(!shouldSendControlPeriodicPing(500, true, 0, true, 200, true));
    assert(shouldSendControlPeriodicPing(600, true, 0, true, 200, true));

    // 5. No unsigned underflow if lastControlPacketMs is 1 ms ahead of sampled nowMs
    assert(!shouldSendControlPeriodicPing(1000, false, 0, true, 1001, true));

    *outLegacyIdleBps = (gfePingsIn10s * ENET_PERIODIC_PING_WIRE_BYTES) / 10;
    *outSunshineIdleBps = (sunshineIdlePingsIn10s * ENET_PERIODIC_PING_WIRE_BYTES) / 10;
    *outSunshineActiveBps = (sunshineActivePingsIn10s * ENET_PERIODIC_PING_WIRE_BYTES) / 10;
}

int main(void) {
    int touchBefore = 0, touchAfter = 0;
    int scrollBefore = 0, scrollAfter = 0;
    int utf8Before = 0, utf8After = 0;
    int pingLegacyBps = 0, pingIdleBps = 0, pingActiveBps = 0;

    testTouchCoalescing(&touchBefore, &touchAfter);
    testHighResScrollCoalescing(&scrollBefore, &scrollAfter);
    testUtf8Batching(&utf8Before, &utf8After);
    testMouseBatchingAndUrgentFlush();
    testPeriodicPingThrottling(&pingLegacyBps, &pingIdleBps, &pingActiveBps);

    // Media UDP ping rates (Video + Audio): 500 ms (2 Hz each) -> 10,000 ms (0.1 Hz each)
    double mediaPingBeforeBps = 2.0 * UDP_MEDIA_PING_WIRE_BYTES * (1000.0 / UDP_PING_INTERVAL_STARTUP_MS);
    double mediaPingAfterBps = 2.0 * UDP_MEDIA_PING_WIRE_BYTES * (1000.0 / UDP_PING_INTERVAL_ESTABLISHED_MS);

    // 1000 Hz gaming mouse: 1 ms (1000 Hz) -> 4 ms (250 Hz)
    int mousePktWireBytes = ENET_ENCRYPTED_INPUT_OVERHEAD_BYTES + (int)sizeof(NV_REL_MOUSE_MOVE_PACKET);
    int mouseBeforeBps = 1000 * mousePktWireBytes;
    int mouseAfterBps = (1000 / MOUSE_BATCHING_INTERVAL_MS) * mousePktWireBytes;

    printf("=== Control & Input Coalescing Wire-Byte Savings ===\n");
    printf("Control periodic pings (idle)   : %5d B/s -> %5d B/s (%.1f%% reduction)\n",
           pingLegacyBps, pingIdleBps, 100.0 * (pingLegacyBps - pingIdleBps) / pingLegacyBps);
    printf("Control periodic pings (active) : %5d B/s -> %5d B/s (%.1f%% reduction)\n",
           pingLegacyBps, pingActiveBps, 100.0 * (pingLegacyBps - pingActiveBps) / pingLegacyBps);
    printf("Video+Audio UDP pings (est.)    : %5.1f B/s -> %5.1f B/s (%.1f%% reduction)\n",
           mediaPingBeforeBps, mediaPingAfterBps, 100.0 * (mediaPingBeforeBps - mediaPingAfterBps) / mediaPingBeforeBps);
    printf("1000 Hz mouse motion (4 ms cap) : %5d B/s -> %5d B/s (%.1f%% reduction)\n",
           mouseBeforeBps, mouseAfterBps, 100.0 * (mouseBeforeBps - mouseAfterBps) / mouseBeforeBps);
    printf("2-finger touch gesture (burst)  : %5d B   -> %5d B   (%.1f%% reduction)\n",
           touchBefore, touchAfter, 100.0 * (touchBefore - touchAfter) / touchBefore);
    printf("Diagonal high-res scroll (burst): %5d B   -> %5d B   (%.1f%% reduction)\n",
           scrollBefore, scrollAfter, 100.0 * (scrollBefore - scrollAfter) / scrollBefore);
    printf("Mixed UTF-8 text paste (66 B)   : %5d B   -> %5d B   (%.1f%% reduction)\n",
           utf8Before, utf8After, 100.0 * (utf8Before - utf8After) / utf8Before);
    puts("All input coalescing, UTF-8 batching, and ping throttling tests passed");
    return 0;
}
