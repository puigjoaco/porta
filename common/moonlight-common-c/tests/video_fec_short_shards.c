// Feed host-style video shards through the real RtpVideoQueue: an unpadded FLAG_EOF data
// shard, and parity coded over a one-shard block's real length (x-ss-video[0].fecShortParity).
// Build with -DLC_DEBUG to also run FEC validation mode and the host-data assertions.
#ifndef RTPV_SOURCE
#define RTPV_SOURCE "../src/RtpVideoQueue.c"
#endif

#define queueRtpPacket captureRtpPacket
#define connectionSendFrameFecStatus captureFecStatus
#include RTPV_SOURCE
#undef queueRtpPacket
#undef connectionSendFrameFecStatus

// Platform.h sets NDEBUG for release builds; keep test assertions active.
#undef NDEBUG
#include <assert.h>
#include <stdio.h>

#define PACKET_SIZE 1392
#define BLOCK_SIZE (PACKET_SIZE + MAX_RTP_HEADER_SIZE)
#define RAW_HEADER_SIZE (sizeof(RTP_PACKET) + 4 + sizeof(NV_VIDEO_PACKET))
#define MAX_SHARDS 32

// Definitions normally provided by other library objects.
STREAM_CONFIGURATION StreamConfig;
CONNECTION_LISTENER_CALLBACKS ListenerCallbacks;
int AppVersionQuad[4];

uint64_t PltGetMicroseconds(void) {
    static uint64_t now = 1000;
    return now += 10;
}

void notifyFrameLost(unsigned int frameNumber, bool speculative) {
    (void)frameNumber;
    (void)speculative;
}

void connectionSawFrame(uint32_t frameIndex) {
    (void)frameIndex;
}

static int fecStatusReports;
void captureFecStatus(PSS_FRAME_FEC_STATUS fecStatus) {
    (void)fecStatus;
    fecStatusReports++;
}

// Reassembled picture data handed to the depacketizer.
static unsigned char received[MAX_SHARDS * BLOCK_SIZE];
static size_t receivedLength;
static int receivedPackets;

void captureRtpPacket(PRTPV_QUEUE_ENTRY entry) {
    int dataOffset = sizeof(RTP_PACKET) + 4;
    PNV_VIDEO_PACKET nv = (PNV_VIDEO_PACKET)((char*)entry->packet + dataOffset);
    int payload = entry->length - dataOffset - (int)sizeof(NV_VIDEO_PACKET);
    assert(payload >= 0 && receivedLength + payload <= sizeof(received));
    assert(nv->flags & FLAG_CONTAINS_PIC_DATA);
    memcpy(&received[receivedLength], nv + 1, payload);
    receivedLength += payload;
    receivedPackets++;
    free(entry->packet);
}

typedef struct {
    unsigned char shard[MAX_SHARDS][BLOCK_SIZE];
    int wireLength[MAX_SHARDS];
    int dataShards;
    int totalShards;
} HOST_FRAME;

// Mirrors linux/src/stream.cpp: insert a header per shard, zero-pad the last data shard,
// Reed-Solomon over `codedLength` bytes, then write the fields set after encoding.
static void packetize(HOST_FRAME* frame, const unsigned char* picture, int pictureLength,
                      uint32_t frameIndex, uint16_t firstSeq, bool shortParity) {
    const int payloadPerShard = BLOCK_SIZE - (int)RAW_HEADER_SIZE;
    int dataShards = (pictureLength + payloadPerShard - 1) / payloadPerShard;
    int lastLength = (int)RAW_HEADER_SIZE + pictureLength - (dataShards - 1) * payloadPerShard;
    int parityShards = (dataShards * 20 + 99) / 100;
    int fecPercentage = 20;
    if (parityShards < 2) {
        parityShards = 2;
        fecPercentage = 100 * parityShards / dataShards;
    }
    int codedLength = (shortParity && dataShards == 1) ? lastLength : BLOCK_SIZE;
    assert(dataShards + parityShards <= MAX_SHARDS);

    memset(frame, 0, sizeof(*frame));
    frame->dataShards = dataShards;
    frame->totalShards = dataShards + parityShards;

    for (int i = 0; i < dataShards; i++) {
        PNV_VIDEO_PACKET nv = (PNV_VIDEO_PACKET)&frame->shard[i][sizeof(RTP_PACKET) + 4];
        int copy = i == dataShards - 1 ? lastLength - (int)RAW_HEADER_SIZE : payloadPerShard;
        nv->frameIndex = frameIndex;
        nv->streamPacketIndex = (uint32_t)(firstSeq + i) << 8;
        nv->multiFecFlags = 0x10;
        nv->multiFecBlocks = 0;
        nv->flags = FLAG_CONTAINS_PIC_DATA | (i == 0 ? FLAG_SOF : 0) | (i == dataShards - 1 ? FLAG_EOF : 0);
        memcpy(nv + 1, picture + i * payloadPerShard, copy);
        frame->wireLength[i] = i == dataShards - 1 ? lastLength : BLOCK_SIZE;
    }

    unsigned char* ptrs[MAX_SHARDS];
    for (int i = 0; i < frame->totalShards; i++) {
        ptrs[i] = frame->shard[i];
    }
    reed_solomon* rs = reed_solomon_new(dataShards, parityShards);
    assert(rs != NULL);
    assert(reed_solomon_encode(rs, ptrs, frame->totalShards, codedLength) == 0);
    reed_solomon_release(rs);

    for (int i = 0; i < frame->totalShards; i++) {
        PRTP_PACKET rtp = (PRTP_PACKET)frame->shard[i];
        PNV_VIDEO_PACKET nv = (PNV_VIDEO_PACKET)&frame->shard[i][sizeof(RTP_PACKET) + 4];
        rtp->header = 0x80 | FLAG_EXTENSION;
        rtp->packetType = 0;
        rtp->sequenceNumber = BE16((uint16_t)(firstSeq + i));
        rtp->timestamp = BE32(frameIndex * 750);
        rtp->ssrc = 0;
        nv->fecInfo = (uint32_t)(i << 12 | dataShards << 22 | fecPercentage << 4);
        nv->multiFecBlocks = 0;
        nv->frameIndex = frameIndex;
        if (i >= dataShards) {
            frame->wireLength[i] = codedLength;
        }
    }
}

// Receive like VideoStream.c: copy the datagram into a packet buffer, fix byte order, queue it.
static void deliver(PRTP_VIDEO_QUEUE queue, const HOST_FRAME* frame, int index) {
    int decryptedSize = BLOCK_SIZE;
    char* buffer = malloc(decryptedSize + sizeof(RTPV_QUEUE_ENTRY));
    assert(buffer != NULL);
    memset(buffer, 0xA5, decryptedSize);  // stale bytes past a short datagram
    memcpy(buffer, frame->shard[index], frame->wireLength[index]);
    PRTP_PACKET packet = (PRTP_PACKET)buffer;
    packet->sequenceNumber = BE16(packet->sequenceNumber);
    packet->timestamp = BE32(packet->timestamp);
    packet->ssrc = BE32(packet->ssrc);
    if (RtpvAddPacket(queue, packet, frame->wireLength[index], (PRTPV_QUEUE_ENTRY)&buffer[decryptedSize]) != RTPF_RET_QUEUED) {
        free(buffer);
    }
}

static uint16_t nextSeq = 1;
static uint32_t nextFrame = 1;

// Send one frame, skipping the shards in dropMask, and check the depacketizer got the picture.
static void runFrame(PRTP_VIDEO_QUEUE queue, int pictureLength, bool shortParity, uint32_t dropMask, const char* name) {
    static unsigned char picture[MAX_SHARDS * BLOCK_SIZE];
    static HOST_FRAME frame;
    for (int i = 0; i < pictureLength; i++) {
        picture[i] = (unsigned char)(i * 31 + nextFrame * 7 + 1);
    }
    packetize(&frame, picture, pictureLength, nextFrame, nextSeq, shortParity);

    receivedLength = 0;
    receivedPackets = 0;
    for (int i = 0; i < frame.totalShards; i++) {
        if (!(dropMask & (1u << i))) {
            deliver(queue, &frame, i);
        }
    }

    assert(receivedPackets == frame.dataShards);
    assert(receivedLength >= (size_t)pictureLength);
    assert(memcmp(received, picture, pictureLength) == 0);
    for (size_t i = pictureLength; i < receivedLength; i++) {
        assert(received[i] == 0);  // recovered EOF shards carry zero padding, as before
    }
    assert(queue->currentFrameNumber == nextFrame + 1);

    int parityLength = frame.wireLength[frame.dataShards];
    printf("ok %-44s data=%d parity=%d eof=%dB parity=%dB wire=%dB\n", name, frame.dataShards,
           frame.totalShards - frame.dataShards, frame.wireLength[frame.dataShards - 1], parityLength,
           frame.wireLength[frame.dataShards - 1] + (frame.dataShards - 1) * BLOCK_SIZE +
               (frame.totalShards - frame.dataShards) * parityLength);

    nextSeq = (uint16_t)(nextSeq + frame.totalShards);
    nextFrame++;
}

int main(void) {
    RTP_VIDEO_QUEUE queue;
    StreamConfig.packetSize = PACKET_SIZE;
    AppVersionQuad[0] = 7;
    AppVersionQuad[1] = 1;
    AppVersionQuad[2] = 431;
    AppVersionQuad[3] = -1;  // Sunshine-style host
    srand(1);
    RtpvInitializeQueue(&queue);

    const int multiShard = 4 * (BLOCK_SIZE - (int)RAW_HEADER_SIZE) + 317;  // 5 data + 2 parity
    const int oneShard = 77;  // idle desktop frame: 1 data + 2 parity

    runFrame(&queue, multiShard, false, 0, "unpadded EOF, no loss");
    runFrame(&queue, multiShard, false, 1u << 1, "unpadded EOF, full shard lost");
    runFrame(&queue, multiShard, false, 1u << 4, "unpadded EOF, EOF shard lost");
#ifndef LC_DEBUG
    // Validation mode drops one more shard itself, so two real losses only fit in release.
    runFrame(&queue, multiShard, false, (1u << 2) | (1u << 4), "unpadded EOF, two shards lost");
#endif
    runFrame(&queue, oneShard, false, 1u << 0, "one shard, full parity, data lost");
    runFrame(&queue, oneShard, true, 0, "one shard, short parity, no loss");
    runFrame(&queue, oneShard, true, 1u << 0, "one shard, short parity, data lost");
    runFrame(&queue, oneShard, true, 1u << 1, "one shard, short parity, parity lost");
#ifndef LC_DEBUG
    runFrame(&queue, oneShard, true, (1u << 0) | (1u << 1), "one shard, short parity, data+parity lost");
#endif
    runFrame(&queue, multiShard, true, 1u << 5, "multi shard ignores short parity");

    RtpvCleanupQueue(&queue);
    printf("video_fec_short_shards: all checks passed (%s, %d FEC status reports)\n",
#ifdef LC_DEBUG
           "debug"
#else
           "release"
#endif
           , fecStatusReports);
    return 0;
}
