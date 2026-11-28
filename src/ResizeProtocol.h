#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static inline uint32_t resizeVersionFromSdp(const char* sdp) {
    const char* name = "a=x-ss-resize.version:1";
    if (sdp == NULL) return 0;
    for (const char* line = sdp; line != NULL && *line; ) {
        if (strncmp(line, name, strlen(name)) == 0 &&
            (line[strlen(name)] == '\r' || line[strlen(name)] == '\n' || line[strlen(name)] == '\0')) return 1;
        line = strchr(line, '\n');
        if (line != NULL) ++line;
    }
    return 0;
}

static inline bool buildResizeRequest(unsigned char packet[8], uint32_t sequence, uint16_t width, uint16_t height) {
    if (sequence == 0 || width < 256 || width > 4096 || height < 256 || height > 4096 || (width & 1) || (height & 1)) return false;
    for (int i = 0; i < 4; ++i) packet[i] = (unsigned char)(sequence >> (8*i));
    packet[4] = (unsigned char)width; packet[5] = (unsigned char)(width >> 8);
    packet[6] = (unsigned char)height; packet[7] = (unsigned char)(height >> 8);
    return true;
}

static inline bool parseResizeResult(const unsigned char* packet, int length,
        uint32_t* sequence, uint8_t* status, uint16_t* width, uint16_t* height) {
    if (packet == NULL || length != 10 || packet[5] != 0) return false;
    *sequence = (uint32_t)packet[0] | (uint32_t)packet[1] << 8 | (uint32_t)packet[2] << 16 | (uint32_t)packet[3] << 24;
    *status = packet[4];
    *width = (uint16_t)(packet[6] | (uint16_t)packet[7] << 8);
    *height = (uint16_t)(packet[8] | (uint16_t)packet[9] << 8);
    return true;
}
