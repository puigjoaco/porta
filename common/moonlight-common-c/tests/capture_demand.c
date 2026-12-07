#undef NDEBUG
#include "CaptureDemandProtocol.h"
#include <assert.h>
#include <stdio.h>

static void chunk(unsigned char p[24], unsigned flags, unsigned index) {
    memset(p, 0, 24);
    p[0] = 1; p[1] = (unsigned char)flags; p[12] = (unsigned char)index; p[14] = 2;
}

int main(void) {
    // Negotiation is an exact, separate line; camera/microphone lines stay untouched for old peers.
    assert(captureDemandVersionFromSdp(NULL) == 0);
    assert(captureDemandVersionFromSdp("a=x-ss-camera.version:1\r\na=x-ss-capture.demand:1\r\n") == 1);
    const char* bad[] = {"a=x-ss-capture.demand:2", "a=x-ss-capture.demand:1x", "a=x-other:x-ss-capture.demand:1",
        "a=x-ss-capture.demand-v:1", "a=x-ss-capture.demand:10"};
    for (unsigned i = 0; i < sizeof(bad)/sizeof(bad[0]); ++i) assert(!captureDemandVersionFromSdp(bad[i]));

    uint8_t kind; bool wanted;
    const unsigned char ok[4] = {1, 1, 0, 0};
    assert(parseCaptureDemand(ok, 4, &kind, &wanted) && kind == CAPTURE_DEMAND_CAMERA && !wanted);
    const unsigned char badv[4] = {2, 1, 0, 0}, badk[4] = {1, 2, 0, 0}, badw[4] = {1, 0, 2, 0}, badr[4] = {1, 0, 1, 1};
    assert(!parseCaptureDemand(badv, 4, &kind, &wanted) && !parseCaptureDemand(badk, 4, &kind, &wanted));
    assert(!parseCaptureDemand(badw, 4, &kind, &wanted) && !parseCaptureDemand(badr, 4, &kind, &wanted));
    assert(!parseCaptureDemand(ok, 3, &kind, &wanted) && !parseCaptureDemand(NULL, 4, &kind, &wanted));

    CAPTURE_DEMAND_STATE s;
    captureDemandReset(&s);
    // Without a resume the flags byte is byte-identical to today's audio frames.
    assert(captureDemandMicrophoneFlags(&s) == 1);
    // Microphone: send until paused, then exactly one STOP, then nothing.
    assert(captureDemandMicrophone(&s, false) == CAPTURE_DEMAND_SEND);
    captureDemandApply(&s, CAPTURE_DEMAND_MICROPHONE, false);
    assert(!captureDemandTakeMicrophoneReset(&s));
    assert(captureDemandMicrophone(&s, false) == CAPTURE_DEMAND_SEND_STOP);
    for (int i = 0; i < 1000; ++i) assert(captureDemandMicrophone(&s, false) == CAPTURE_DEMAND_DROP);
    // Resume: frames encoded before the encoder reset are held back; the next is sent.
    captureDemandApply(&s, CAPTURE_DEMAND_MICROPHONE, true);
    assert(captureDemandMicrophone(&s, false) == CAPTURE_DEMAND_DROP);
    assert(captureDemandTakeMicrophoneReset(&s));
    assert(!captureDemandTakeMicrophoneReset(&s));
    assert(captureDemandMicrophone(&s, false) == CAPTURE_DEMAND_SEND);
    assert(captureDemandMicrophoneFlags(&s) == (1 | 1 << 2));  // New codec epoch after the reset.
    // Pause and resume between two capture callbacks: no STOP is sent, but the
    // epoch still changes, so the host restarts its decoder with the encoder.
    captureDemandApply(&s, CAPTURE_DEMAND_MICROPHONE, false);
    captureDemandApply(&s, CAPTURE_DEMAND_MICROPHONE, true);
    assert(captureDemandMicrophone(&s, false) == CAPTURE_DEMAND_DROP);
    assert(captureDemandTakeMicrophoneReset(&s));
    assert(captureDemandMicrophone(&s, false) == CAPTURE_DEMAND_SEND);
    assert(captureDemandMicrophoneFlags(&s) == (1 | 2 << 2));
    for (int i = 0; i < 62; ++i) {
        captureDemandApply(&s, CAPTURE_DEMAND_MICROPHONE, false);
        captureDemandApply(&s, CAPTURE_DEMAND_MICROPHONE, true);
        assert(captureDemandTakeMicrophoneReset(&s));
    }
    assert(captureDemandMicrophoneFlags(&s) == 1);  // Six-bit epoch wraps.
    // A sender that never polls still resumes after a bounded number of frames.
    captureDemandApply(&s, CAPTURE_DEMAND_MICROPHONE, false);
    assert(captureDemandMicrophone(&s, false) == CAPTURE_DEMAND_SEND_STOP);
    captureDemandApply(&s, CAPTURE_DEMAND_MICROPHONE, true);
    for (int i = 0; i < CAPTURE_DEMAND_MAX_RESET_DROPS; ++i) assert(captureDemandMicrophone(&s, false) == CAPTURE_DEMAND_DROP);
    assert(captureDemandMicrophone(&s, false) == CAPTURE_DEMAND_SEND);
    // An explicit STOP (mute) always passes and re-arms: the next frame reaches the host.
    captureDemandApply(&s, CAPTURE_DEMAND_MICROPHONE, false);
    assert(captureDemandMicrophone(&s, false) == CAPTURE_DEMAND_SEND_STOP);
    assert(captureDemandMicrophone(&s, true) == CAPTURE_DEMAND_SEND);
    assert(captureDemandMicrophone(&s, false) == CAPTURE_DEMAND_SEND);
    // A repeated resume while already sending changes nothing.
    captureDemandApply(&s, CAPTURE_DEMAND_MICROPHONE, true);
    assert(!captureDemandTakeMicrophoneReset(&s));
    assert(captureDemandMicrophone(&s, false) == CAPTURE_DEMAND_SEND);

    // Camera: paused chunks drop silently; resume requests one IDR and waits for its first chunk.
    unsigned char p[24];
    chunk(p, 0, 1);
    assert(captureDemandCamera(&s, p) == CAPTURE_DEMAND_SEND);
    captureDemandApply(&s, CAPTURE_DEMAND_CAMERA, false);
    assert(!captureDemandTakeKeyRequest(&s));
    chunk(p, 1, 0);
    assert(captureDemandCamera(&s, p) == CAPTURE_DEMAND_DROP);
    captureDemandApply(&s, CAPTURE_DEMAND_CAMERA, true);
    assert(captureDemandTakeKeyRequest(&s) && !captureDemandTakeKeyRequest(&s));
    chunk(p, 0, 0); assert(captureDemandCamera(&s, p) == CAPTURE_DEMAND_DROP);
    chunk(p, 1, 1); assert(captureDemandCamera(&s, p) == CAPTURE_DEMAND_DROP);
    chunk(p, 1, 0); assert(captureDemandCamera(&s, p) == CAPTURE_DEMAND_SEND);
    chunk(p, 1, 1); assert(captureDemandCamera(&s, p) == CAPTURE_DEMAND_SEND);
    chunk(p, 0, 0); assert(captureDemandCamera(&s, p) == CAPTURE_DEMAND_SEND);
    // STOP always passes and re-arms, so a re-enabled camera reaches the host.
    captureDemandApply(&s, CAPTURE_DEMAND_CAMERA, false);
    chunk(p, 2, 0); p[14] = 0;
    assert(captureDemandCamera(&s, p) == CAPTURE_DEMAND_SEND);
    chunk(p, 1, 0); assert(captureDemandCamera(&s, p) == CAPTURE_DEMAND_SEND);
    // Microphone and camera are independent.
    captureDemandApply(&s, CAPTURE_DEMAND_CAMERA, false);
    assert(captureDemandMicrophone(&s, false) == CAPTURE_DEMAND_SEND);
    assert(cameraAutoDemandVersionFromSdp("a=x-ss-camera.autoDemand:1\r\n") == 1);
    assert(!cameraAutoDemandVersionFromSdp(NULL));
    assert(!cameraAutoDemandVersionFromSdp("a=x-ss-camera.autoDemand:10\r\n"));
    assert(!cameraAutoDemandVersionFromSdp("a=x-other:x-ss-camera.autoDemand:1\r\n"));
    // A new client against an older demand host must never release on pause:
    // that host treats STOP as user off and cannot send a later resume.
    captureDemandReset(&s);
    for (int i = 0; i < 5; ++i) {
        captureDemandApply(&s, CAPTURE_DEMAND_CAMERA, false);
        assert(captureDemandCameraWanted(&s, false));
        chunk(p, 1, 0);
        assert(captureDemandCamera(&s, p) == CAPTURE_DEMAND_DROP);
        captureDemandApply(&s, CAPTURE_DEMAND_CAMERA, true);
        assert(captureDemandCameraWanted(&s, false));
        assert(captureDemandTakeKeyRequest(&s));
        assert(captureDemandCamera(&s, p) == CAPTURE_DEMAND_SEND);
    }
    captureDemandReset(&s);
    assert(!captureDemandCameraWanted(&s, true)); // Automatic waits for initial demand.
    assert(captureDemandCameraWanted(&s, false)); // Old hosts retain bootstrap.
    for (int i = 0; i < 5; ++i) {
        captureDemandApply(&s, CAPTURE_DEMAND_CAMERA, false);
        chunk(p, 2, 0); p[14] = 0;
        assert(captureDemandCamera(&s, p) == CAPTURE_DEMAND_SEND);
        assert(!captureDemandCameraWanted(&s, true)); // STOP must not create demand.
        assert(captureDemandCameraWanted(&s, false)); // Old hosts must keep capture armed.
        captureDemandApply(&s, CAPTURE_DEMAND_CAMERA, true);
        assert(captureDemandCameraWanted(&s, true));
        assert(captureDemandTakeKeyRequest(&s));
        assert(captureDemandCameraWanted(&s, true)); // Observation is not consumed.
    }
    puts("Capture demand negotiation and gating passed");
    return 0;
}
