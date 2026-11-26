#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

// Private camera v1: Annex-B H.264, 768 data bytes so the encrypted packet fits MTU 900.
#define CAMERA_CHUNK_DATA 768
#define CAMERA_HEADER_SIZE 24
#define CAMERA_MAX_CHUNKS 512
#define CAMERA_FLAG_KEYFRAME 1
#define CAMERA_FLAG_STOP 2

static inline uint32_t cameraVersionFromSdp(const char* sdp) {
    const char* name = "a=x-ss-camera.version:1";
    if (sdp == NULL) return 0;
    for (const char* line = sdp; line != NULL && *line; ) {
        if (strncmp(line, name, strlen(name)) == 0 &&
            (line[strlen(name)] == '\r' || line[strlen(name)] == '\n' || line[strlen(name)] == '\0')) return 1;
        line = strchr(line, '\n');
        if (line != NULL) ++line;
    }
    return 0;
}

// Validates the entire envelope, including stop shape and canonical chunk lengths.
static inline bool validCameraChunk(const unsigned char* p, int length) {
    if (p == NULL || length < CAMERA_HEADER_SIZE || length > CAMERA_HEADER_SIZE + CAMERA_CHUNK_DATA ||
        p[0] != 1 || (p[1] & ~3) || p[4] || p[5] || p[6] || p[7]) return false;
    unsigned rotation = p[2] | (unsigned)p[3] << 8;
    unsigned index = p[12] | (unsigned)p[13] << 8;
    unsigned count = p[14] | (unsigned)p[15] << 8;
    if (rotation != 0 && rotation != 90 && rotation != 180 && rotation != 270) return false;
    if (p[1] & CAMERA_FLAG_STOP)
        return p[1] == CAMERA_FLAG_STOP && index == 0 && count == 0 && length == CAMERA_HEADER_SIZE;
    return count > 0 && count <= CAMERA_MAX_CHUNKS && index < count && length > CAMERA_HEADER_SIZE &&
           (index + 1 == count || length == CAMERA_HEADER_SIZE + CAMERA_CHUNK_DATA);
}
