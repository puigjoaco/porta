#undef NDEBUG
// Measures the wire bytes of input bursts. The real input send thread serializes each
// scenario; every captured packet is then replayed, with its real size, flags, channel and
// flush decision, through a real ENet client/server pair on 127.0.0.1. Bytes are what ENet
// put on the socket in both directions (data and ACKs) plus 28 B of IPv4+UDP per datagram.
//
// Build with -DINPUT_STREAM_BASELINE -DINPUT_STREAM_SOURCE='"/path/to/old/InputStream.c"'
// to measure an older send path with the same scenarios.
#ifndef INPUT_STREAM_SOURCE
#define INPUT_STREAM_SOURCE "../src/InputStream.c"
#endif
#define sendInputPacketOnControlStream captureInputPacket
#define flushInputOnControlStream captureFlush
#define isControlDataInTransit captureInTransit
#include INPUT_STREAM_SOURCE
#undef NDEBUG
#include <assert.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>

// sendMessageEnet() wraps each input packet in an 8 B encrypted header, a 16 B GCM tag and
// a 4 B V2 header before handing it to ENet.
#define ENCRYPTED_CONTROL_FRAMING_BYTES 28
#define IPV4_UDP_HEADER_BYTES 28

typedef struct {
    int length;
    uint8_t channelId;
    uint32_t flags;
    bool moreData;
} SENT_PACKET;

static SENT_PACKET sent[512];
static int sentCount;

int captureInputPacket(unsigned char* data, int length, uint8_t channelId, uint32_t flags, bool moreData) {
    (void)data;
    assert(sentCount < 512);
    sent[sentCount].length = length;
    sent[sentCount].channelId = channelId;
    sent[sentCount].flags = flags;
    sent[sentCount].moreData = moreData;
    sentCount++;
    return 0;
}

void captureFlush(void) {}

bool captureInTransit(void) {
    return false;
}

static void startScenario(void) {
    sentCount = 0;
    assert(PltCreateMutex(&batchedInputMutex) == 0);
    LbqInitializeLinkedBlockingQueue(&packetQueue, MAX_QUEUED_INPUT_PACKETS);
    LbqInitializeLinkedBlockingQueue(&packetHolderFreeList, MAX_QUEUED_INPUT_PACKETS);
    initialized = true;
    encryptedControlStream = true;
    AppVersionQuad[0] = 7;
    AppVersionQuad[1] = 1;
    AppVersionQuad[2] = 431;
    AppVersionQuad[3] = -1; // Sunshine-based host
    needsBatchedScroll = false;
    batchedScrollDelta = 0;
    SunshineFeatureFlags = LI_FF_PEN_TOUCH_EVENTS;
#ifndef INPUT_STREAM_BASELINE
    Utf8TextBatchVersion = 1; // A host that advertises batching
#endif
    memset(&currentRelativeMouseState, 0, sizeof(currentRelativeMouseState));
    currentQueuedAbsoluteMousePacket = NULL;
}

// Everything in the scenario was queued while the send thread was busy.
static void finishScenario(void) {
    LbqSignalQueueDrain(&packetQueue);
    assert(PltCreateThread("BenchInput", inputSendThreadProc, NULL, &inputSendThread) == 0);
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

static void drainEvents(ENetHost* host) {
    ENetEvent event;
    while (enet_host_service(host, &event, 0) > 0) {
        if (event.type == ENET_EVENT_TYPE_RECEIVE) {
            enet_packet_destroy(event.packet);
        }
    }
}

static long replayOverEnet(int* datagrams) {
    struct sockaddr_in loopback;
    ENetAddress serverAddress;
    ENetEvent event;

    memset(&loopback, 0, sizeof(loopback));
    loopback.sin_family = AF_INET;
    loopback.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    enet_address_set_address(&serverAddress, (struct sockaddr*)&loopback, sizeof(loopback));

    ENetHost* server = enet_host_create(AF_INET, &serverAddress, 1, CTRL_CHANNEL_COUNT, 0, 0);
    ENetHost* client = enet_host_create(AF_INET, NULL, 1, CTRL_CHANNEL_COUNT, 0, 0);
    assert(server != NULL && client != NULL);
    ENetPeer* peer = enet_host_connect(client, &server->address, CTRL_CHANNEL_COUNT, 0);
    assert(peer != NULL);

    bool serverConnected = false;
    bool clientConnected = false;
    uint64_t start = PltGetMillis();
    while ((!serverConnected || !clientConnected) && PltGetMillis() - start < 2000) {
        if (enet_host_service(server, &event, 1) > 0 && event.type == ENET_EVENT_TYPE_CONNECT) {
            serverConnected = true;
        }
        if (enet_host_service(client, &event, 1) > 0 && event.type == ENET_EVENT_TYPE_CONNECT) {
            clientConnected = true;
        }
    }
    assert(serverConnected && clientConnected);
    drainEvents(server);
    drainEvents(client);

    client->totalSentData = client->totalSentPackets = 0;
    server->totalSentData = server->totalSentPackets = 0;

    for (int i = 0; i < sentCount; i++) {
        ENetPacket* packet = enet_packet_create(NULL, (size_t)(ENCRYPTED_CONTROL_FRAMING_BYTES + sent[i].length), sent[i].flags);
        assert(packet != NULL);
        memset(packet->data, 0xA5, packet->dataLength);
        uint8_t channelId = sent[i].channelId < peer->channelCount ? sent[i].channelId : 0;
        assert(enet_peer_send(peer, channelId, packet) == 0);
        if (!sent[i].moreData) {
            // Same as sendMessageEnet(): send now; the host then reads and ACKs.
            enet_host_service(client, NULL, 0);
            drainEvents(server);
            drainEvents(client);
        }
    }
    enet_host_flush(client);

    start = PltGetMillis();
    while (peer->reliableDataInTransit != 0 && PltGetMillis() - start < 1000) {
        drainEvents(server);
        drainEvents(client);
        PltSleepMs(1);
    }
    assert(peer->reliableDataInTransit == 0);

    *datagrams = (int)(client->totalSentPackets + server->totalSentPackets);
    long bytes = (long)client->totalSentData + (long)server->totalSentData +
                 (long)IPV4_UDP_HEADER_BYTES * *datagrams;

    enet_peer_reset(peer);
    enet_host_destroy(client);
    enet_host_destroy(server);
    return bytes;
}

static void report(const char* name, int calls) {
    int datagrams;
    long bytes = replayOverEnet(&datagrams);
    printf("%-34s calls=%3d input_packets=%3d datagrams=%3d wire_bytes=%5ld\n",
           name, calls, sentCount, datagrams, bytes);
}

int main(void) {
    assert(enet_initialize() == 0);

    // Two fingers drag: 2 downs, 8 move frames for each finger, 2 ups.
    startScenario();
    int calls = 0;
    LiSendTouchEvent(LI_TOUCH_EVENT_DOWN, 1, 0.2f, 0.2f, 0.5f, 0.01f, 0.01f, 0); calls++;
    LiSendTouchEvent(LI_TOUCH_EVENT_DOWN, 2, 0.8f, 0.8f, 0.5f, 0.01f, 0.01f, 0); calls++;
    for (int i = 1; i <= 8; i++) {
        LiSendTouchEvent(LI_TOUCH_EVENT_MOVE, 1, 0.2f + 0.01f * i, 0.2f, 0.5f, 0.01f, 0.01f, 0); calls++;
        LiSendTouchEvent(LI_TOUCH_EVENT_MOVE, 2, 0.8f - 0.01f * i, 0.8f, 0.5f, 0.01f, 0.01f, 0); calls++;
    }
    LiSendTouchEvent(LI_TOUCH_EVENT_UP, 1, 0.28f, 0.2f, 0.0f, 0.0f, 0.0f, 0); calls++;
    LiSendTouchEvent(LI_TOUCH_EVENT_UP, 2, 0.72f, 0.8f, 0.0f, 0.0f, 0.0f, 0); calls++;
    finishScenario();
    report("touch: 2-finger drag burst", calls);

    // Smooth two-axis trackpad scroll: 10 vertical and 10 horizontal steps.
    startScenario();
    calls = 0;
    for (int i = 0; i < 10; i++) {
        LiSendHighResScrollEvent(12); calls++;
        LiSendHighResHScrollEvent(-8); calls++;
    }
    finishScenario();
    report("scroll: 2-axis trackpad burst", calls);

    // One IME or paste commit of 39 code points (46 bytes).
    const char* commit = "Hola, \xC2\xBF" "c\xC3\xB3" "mo est\xC3\xA1s? Todo bien por aqu\xC3\xAD \xF0\x9F\x91\x8B";
    startScenario();
    LiSendUtf8TextEvent(commit, (unsigned int)strlen(commit));
    finishScenario();
    report("text: one 39-code-point commit", 1);

    // Ordinary typing: one character per call, so nothing to merge.
    startScenario();
    for (int i = 0; i < 10; i++) {
        LiSendUtf8TextEvent("a", 1);
    }
    finishScenario();
    report("text: 10 single-key commits", 10);

    // Reference only (unchanged): one periodic control ping, a reliable 0x0200 message with
    // an 8 B payload on the generic channel, sent alone every 100 ms, plus its ACK.
    sentCount = 1;
    sent[0].length = 8;
    sent[0].channelId = CTRL_CHANNEL_GENERIC;
    sent[0].flags = ENET_PACKET_FLAG_RELIABLE;
    sent[0].moreData = false;
    report("reference: one control ping", 1);

    enet_deinitialize();
    return 0;
}
