#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

// Private extension: 48 kHz mono, v1 = 20 ms; v2 = 5 ms restricted-low-delay Opus.
// Hosts advertise both versions so existing v1 clients still find their exact attribute.
// Match a whole attribute/value, so unknown versions and similarly named keys cannot opt in.
static inline uint32_t microphoneVersionFromSdp(const char* sdp) {
    const char* name = "a=x-ss-microphone.version:";
    uint32_t version = 0;
    if (sdp == NULL) return 0;
    const char* line = sdp;
    while (*line) {
        if (strncmp(line, name, strlen(name)) == 0) {
            const char* value = line + strlen(name);
            if ((value[0] == '1' || value[0] == '2') &&
                (value[1] == '\r' || value[1] == '\n' || value[1] == '\0') &&
                (uint32_t)(value[0] - '0') > version) version = value[0] - '0';
        }
        line = strchr(line, '\n');
        if (line == NULL) break;
        ++line;
    }
    return version;
}

// Returns the complete payload length, or -1 on malformed/oversized input.
static inline int buildMicrophoneFrameVersion(unsigned char packet[1040], const unsigned char* opus,
                                      int length, uint32_t sequence, uint64_t timestamp, uint32_t version) {
    if (version != 1 && version != 2) return -1;
    if (length < 0 || length > 1024 || (length && opus == NULL)) return -1;
    packet[0] = (unsigned char)version;
    packet[1] = length ? 1 : 0;
    int samples = version == 2 ? 240 : 960;
    packet[2] = (unsigned char)samples; packet[3] = (unsigned char)(samples >> 8);
    for (int i = 0; i < 4; i++) packet[4+i] = (unsigned char)(sequence >> (8*i));
    for (int i = 0; i < 8; i++) packet[8+i] = (unsigned char)(timestamp >> (8*i));
    if (length) memcpy(packet + 16, opus, length);
    return 16 + length;
}

// Preserve the v1 helper for existing callers and byte-for-byte compatibility tests.
static inline int buildMicrophoneFrame(unsigned char packet[1040], const unsigned char* opus,
                                      int length, uint32_t sequence, uint64_t timestamp) {
    return buildMicrophoneFrameVersion(packet, opus, length, sequence, timestamp, 1);
}
