#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

// Private v1 extension: 48 kHz mono, one 20 ms Opus packet per encrypted ENet message.
// Match a whole attribute/value, so unknown versions and similarly named keys cannot opt in.
static inline uint32_t microphoneVersionFromSdp(const char* sdp) {
    const char* name = "a=x-ss-microphone.version:1";
    if (sdp == NULL) return 0;
    const char* line = sdp;
    while (*line) {
        if (strncmp(line, name, strlen(name)) == 0 &&
            (line[strlen(name)] == '\r' || line[strlen(name)] == '\n' || line[strlen(name)] == '\0')) return 1;
        line = strchr(line, '\n');
        if (line == NULL) break;
        ++line;
    }
    return 0;
}

// Returns the complete payload length, or -1 on malformed/oversized input.
static inline int buildMicrophoneFrame(unsigned char packet[1040], const unsigned char* opus,
                                      int length, uint32_t sequence, uint64_t timestamp) {
    if (length < 0 || length > 1024 || (length && opus == NULL)) return -1;
    packet[0] = 1;
    packet[1] = length ? 1 : 0;
    packet[2] = 0xC0; packet[3] = 0x03;
    for (int i = 0; i < 4; i++) packet[4+i] = (unsigned char)(sequence >> (8*i));
    for (int i = 0; i < 8; i++) packet[8+i] = (unsigned char)(timestamp >> (8*i));
    if (length) memcpy(packet + 16, opus, length);
    return 16 + length;
}
