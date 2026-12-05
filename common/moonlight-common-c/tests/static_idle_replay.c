#undef NDEBUG
// Drive the real RTP video queue with what a static-idle host sends: a burst of
// frames, then verbatim replays of the final frame while the screen is unchanged.
#define connectionSawFrame captureSawFrame
#define notifyFrameLost captureFrameLost
#define queueRtpPacket captureCompletedPacket
#define connectionSendFrameFecStatus captureFecStatus
#include "../src/RtpVideoQueue.c"
// Platform.h sets NDEBUG for release builds; keep test assertions active.
#undef NDEBUG
#include <assert.h>
#include <stdio.h>

static int sawFrames, lostFrames, lastLost, completedPackets;

void captureSawFrame(uint32_t frameIndex) { (void)frameIndex; sawFrames++; }
void captureFrameLost(unsigned int frameNumber, bool speculative) { (void)speculative; lostFrames++; lastLost = (int)frameNumber; }
void captureCompletedPacket(PRTPV_QUEUE_ENTRY entry) { completedPackets++; free(entry->packet); }
void captureFecStatus(PSS_FRAME_FEC_STATUS status) { (void)status; }

#define PACKET_BYTES 64

// One-packet frame as the host packetizes it (no parity): RTP header with
// extension, NV_VIDEO_PACKET, payload. Returns the queue's verdict.
static int deliver(PRTP_VIDEO_QUEUE queue, uint16_t seq, uint32_t frame) {
    char* buffer = calloc(1, PACKET_BYTES + sizeof(RTPV_QUEUE_ENTRY));
    PRTP_PACKET rtp = (PRTP_PACKET)buffer;
    rtp->header = 0x80 | FLAG_EXTENSION;
    rtp->sequenceNumber = seq; // host order, as VideoStream.c converts before queueing
    rtp->timestamp = frame * 750;
    PNV_VIDEO_PACKET nv = (PNV_VIDEO_PACKET)(buffer + sizeof(RTP_PACKET) + 4);
    nv->frameIndex = LE32(frame);
    nv->streamPacketIndex = LE32((uint32_t)seq << 8);
    nv->flags = FLAG_CONTAINS_PIC_DATA | FLAG_SOF | FLAG_EOF;
    nv->multiFecFlags = 0x10;
    nv->multiFecBlocks = 0;
    nv->fecInfo = LE32(1u << 22); // 1 data shard, fec index 0, 0% parity
    int ret = RtpvAddPacket(queue, rtp, PACKET_BYTES, (PRTPV_QUEUE_ENTRY)&buffer[PACKET_BYTES]);
    if (ret != RTPF_RET_QUEUED) {
        free(buffer);
    }
    return ret;
}

int main(void) {
    AppVersionQuad[0] = 7;
    AppVersionQuad[1] = 1;
    AppVersionQuad[2] = 431;
    AppVersionQuad[3] = -1;
    StreamConfig.packetSize = PACKET_BYTES - (int)(sizeof(RTP_PACKET) + 4);

    RTP_VIDEO_QUEUE queue;
    RtpvInitializeQueue(&queue);

    // Frames 1-3 arrive; the screen goes idle after frame 3.
    for (uint32_t frame = 1; frame <= 3; frame++) {
        assert(deliver(&queue, (uint16_t)(frame - 1), frame) == RTPF_RET_QUEUED);
    }
    assert(sawFrames == 3 && completedPackets == 3 && lostFrames == 0);

    // Replays of a frame the client already has: dropped, no frame, loss or
    // quality-statistics side effects (no "slow connection" input).
    for (int replay = 0; replay < 5; replay++) {
        assert(deliver(&queue, 2, 3) == RTPF_RET_REJECTED);
    }
    assert(sawFrames == 3 && completedPackets == 3 && lostFrames == 0);

    // A Wi-Fi outage swallows a whole change: frame 4, its convergence repeats
    // 5-8 and the final frame 9, including the first replays of frame 9.
    // When the link returns, the next replay of frame 9 reveals the gap and the
    // client asks for recovery (RFI from frame 8, or IDR).
    assert(deliver(&queue, 8, 9) == RTPF_RET_QUEUED);
    assert(lostFrames == 1 && lastLost == 8);
    assert(sawFrames == 4);

    // Later replays of frame 9 are dropped again.
    assert(deliver(&queue, 8, 9) == RTPF_RET_REJECTED);
    assert(lostFrames == 1 && sawFrames == 4);

    RtpvCleanupQueue(&queue);

    // The outage spans so much host video that RTP sequence numbers move 32768-65535
    // ahead of the client's window (16-bit wrap: they look older). The frame number
    // is newer, so the replay must still resynchronize instead of being dropped
    // forever (every replay repeats the same sequence numbers).
    const uint16_t jumps[] = {32768, 37997, 65535};
    for (unsigned j = 0; j < sizeof(jumps) / sizeof(jumps[0]); j++) {
        RtpvInitializeQueue(&queue);
        sawFrames = lostFrames = completedPackets = 0;
        for (uint32_t frame = 1; frame <= 3; frame++) {
            assert(deliver(&queue, (uint16_t)(frame - 1), frame) == RTPF_RET_QUEUED);
        }
        const uint16_t replaySeq = (uint16_t)(3 + jumps[j]);
        assert(isBefore16(replaySeq, queue.nextContiguousSequenceNumber));
        assert(deliver(&queue, replaySeq, 4000) == RTPF_RET_QUEUED);
        assert(lostFrames == 1 && lastLost == 3999 && sawFrames == 4 && completedPackets == 4);
        // Further replays of that frame are duplicates again.
        assert(deliver(&queue, replaySeq, 4000) == RTPF_RET_REJECTED);
        assert(lostFrames == 1 && sawFrames == 4 && completedPackets == 4);
        // Ordinary reordering is unaffected: an older frame with an older sequence
        // number is still rejected.
        assert(deliver(&queue, 1, 2) == RTPF_RET_REJECTED);
        // And a stale packet of an older frame from before the jump stays rejected
        // even though its sequence number now looks newer.
        assert(deliver(&queue, (uint16_t)(replaySeq + 1), 3) == RTPF_RET_REJECTED);
        assert(lostFrames == 1 && sawFrames == 4);
        RtpvCleanupQueue(&queue);
    }

    printf("static idle replay: duplicates ignored, whole-burst loss detected, sequence jumps resynchronized\n");
    return 0;
}
