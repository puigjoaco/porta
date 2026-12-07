#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

// Private capture demand v1. A host that advertises it may tell a client that
// announced it to pause the reverse microphone or camera while no host
// application consumes that device, and to resume when one does. Legacy clients keep capturing and gate transport. Automatic camera clients
// release their stream while paused and reconnect with an IDR on resume.
#define CAPTURE_DEMAND_TYPE 0x5509
#define CAPTURE_DEMAND_MICROPHONE 0
#define CAPTURE_DEMAND_CAMERA 1

static inline uint32_t captureDemandVersionFromSdp(const char* sdp) {
    const char* name = "a=x-ss-capture.demand:1";
    if (sdp == NULL) return 0;
    for (const char* line = sdp; line != NULL && *line; ) {
        if (strncmp(line, name, strlen(name)) == 0 &&
            (line[strlen(name)] == '\r' || line[strlen(name)] == '\n' || line[strlen(name)] == '\0')) return 1;
        line = strchr(line, '\n');
        if (line != NULL) ++line;
    }
    return 0;
}

// Automatic camera clients wait for demand before opening their camera. This
// separate capability keeps the data-armed bootstrap of older hosts/clients.
static inline uint32_t cameraAutoDemandVersionFromSdp(const char* sdp) {
    const char* name = "a=x-ss-camera.autoDemand:1";
    if (sdp == NULL) return 0;
    for (const char* line = sdp; line != NULL && *line; ) {
        if (strncmp(line, name, strlen(name)) == 0 &&
            (line[strlen(name)] == '\r' || line[strlen(name)] == '\n' || line[strlen(name)] == '\0')) return 1;
        line = strchr(line, '\n');
        if (line != NULL) ++line;
    }
    return 0;
}

// Payload: version 1, kind (0 microphone, 1 camera), wanted (0 or 1), reserved zero.
static inline bool parseCaptureDemand(const unsigned char* p, int length, uint8_t* kind, bool* wanted) {
    if (p == NULL || length != 4 || p[0] != 1 || p[1] > 1 || p[2] > 1 || p[3] != 0) return false;
    *kind = p[1];
    *wanted = p[2] != 0;
    return true;
}

// A resumed microphone waits for the sender to reset its Opus encoder. Frames
// encoded after the reset carry a new codec epoch in flag bits 2-7, and the host
// restarts its jitter buffer and decoder when the epoch changes, so both sides
// stay in step even if the pause STOP was lost or never sent. Senders poll
// before each encode, so this costs at most one frame. The bound only protects
// a sender that never polls (its epoch is unchanged then).
#define CAPTURE_DEMAND_MAX_RESET_DROPS 32

// Client transport gate. Callers serialize access. Until the host says
// otherwise, and after every explicit STOP, capture is sent as before: the
// host learns that capture is armed only from data, so a re-armed capture must
// always reach it once.
typedef struct _CAPTURE_DEMAND_STATE {
    bool microphoneWanted;
    bool microphonePauseStopSent;
    bool microphoneResetPending;
    int microphoneResetDrops;
    uint8_t microphoneEpoch;
    bool cameraWanted;
    bool cameraDemandKnown;
    bool cameraCaptureWanted; // Host observation, independent of the legacy STOP reset.
    bool cameraNeedKey;
    bool cameraKeyRequest;
} CAPTURE_DEMAND_STATE, *PCAPTURE_DEMAND_STATE;

enum { CAPTURE_DEMAND_SEND = 0, CAPTURE_DEMAND_DROP = 1, CAPTURE_DEMAND_SEND_STOP = 2 };

static inline void captureDemandReset(PCAPTURE_DEMAND_STATE s) {
    s->microphoneWanted = true;
    s->microphonePauseStopSent = false;
    s->microphoneResetPending = false;
    s->microphoneResetDrops = 0;
    s->microphoneEpoch = 0;
    s->cameraWanted = true;
    s->cameraDemandKnown = false;
    s->cameraCaptureWanted = true;
    s->cameraNeedKey = false;
    s->cameraKeyRequest = false;
}

static inline void captureDemandApply(PCAPTURE_DEMAND_STATE s, uint8_t kind, bool wanted) {
    if (kind == CAPTURE_DEMAND_MICROPHONE) {
        if (wanted && !s->microphoneWanted) {
            s->microphoneResetPending = true;
            s->microphoneResetDrops = 0;
        }
        s->microphoneWanted = wanted;
    }
    else {
        // The legacy STOP reset must not hide a resume from automatic clients.
        if (wanted && (!s->cameraWanted || !s->cameraCaptureWanted)) {
            s->cameraKeyRequest = true;
            s->cameraNeedKey = true;
        }
        s->cameraDemandKnown = true;
        s->cameraCaptureWanted = wanted;
        if (!wanted) s->cameraNeedKey = true;
        s->cameraWanted = wanted;
    }
}

// Decide one microphone frame. A paused microphone sends one sequenced STOP,
// reusing the first dropped frame's sequence, so the host releases its jitter
// buffer at once; resumed audio has newer sequences and starts a fresh queue.
static inline int captureDemandMicrophone(PCAPTURE_DEMAND_STATE s, bool stop) {
    if (stop) {
        s->microphoneWanted = true;
        s->microphonePauseStopSent = false;
        s->microphoneResetPending = false;
        return CAPTURE_DEMAND_SEND;
    }
    if (s->microphoneWanted) {
        if (s->microphoneResetPending) {
            // Encoded before the sender saw the reset request.
            if (++s->microphoneResetDrops <= CAPTURE_DEMAND_MAX_RESET_DROPS) return CAPTURE_DEMAND_DROP;
            s->microphoneResetPending = false;
        }
        s->microphonePauseStopSent = false;
        return CAPTURE_DEMAND_SEND;
    }
    if (s->microphonePauseStopSent) return CAPTURE_DEMAND_DROP;
    s->microphonePauseStopSent = true;
    return CAPTURE_DEMAND_SEND_STOP;
}

// Decide one validated camera chunk. A paused camera drops silently (not an
// error, so senders do not force an IDR on every frame). After a resume it
// drops until the first chunk of an IDR, which the host needs to decode.
static inline int captureDemandCamera(PCAPTURE_DEMAND_STATE s, const unsigned char* chunk) {
    unsigned index = chunk[12] | (unsigned)chunk[13] << 8;
    if (chunk[1] & 2) {
        s->cameraWanted = true;
        s->cameraNeedKey = false;
        s->cameraKeyRequest = false;
        return CAPTURE_DEMAND_SEND;
    }
    if (!s->cameraWanted) {
        s->cameraNeedKey = true;
        return CAPTURE_DEMAND_DROP;
    }
    if (s->cameraNeedKey) {
        if (!(chunk[1] & 1) || index != 0) return CAPTURE_DEMAND_DROP;
        s->cameraNeedKey = false;
    }
    return CAPTURE_DEMAND_SEND;
}

// True once after a microphone resume: reset the encoder before the next encode.
static inline bool captureDemandTakeMicrophoneReset(PCAPTURE_DEMAND_STATE s) {
    bool request = s->microphoneWanted && s->microphoneResetPending;
    if (request) {
        s->microphoneResetPending = false;
        s->microphoneEpoch = (uint8_t)((s->microphoneEpoch + 1) & 63);
    }
    return request;
}

// Flags byte for a microphone data frame: audio bit plus the current codec epoch.
// Stays exactly 1 until a negotiated host first resumes a paused microphone.
static inline unsigned char captureDemandMicrophoneFlags(PCAPTURE_DEMAND_STATE s) {
    return (unsigned char)(1 | (s->microphoneEpoch << 2));
}

static inline bool captureDemandTakeKeyRequest(PCAPTURE_DEMAND_STATE s) {
    bool request = s->cameraKeyRequest;
    s->cameraKeyRequest = false;
    return request;
}

// Automatic mode waits for the host's initial observation. Legacy hosts keep
// capturing and gate transport: their STOP disarms demand until new data arrives.
// STOP must never overwrite the automatic mode observation.
static inline bool captureDemandCameraWanted(PCAPTURE_DEMAND_STATE s, bool automatic) {
    return !automatic || (s->cameraDemandKnown && s->cameraCaptureWanted);
}
