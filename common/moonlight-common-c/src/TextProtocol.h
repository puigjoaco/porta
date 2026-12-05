#pragma once
#include <stdint.h>
#include <string.h>

// Hosts that type every code point of a multi-code-point UTF-8 text packet advertise this line.
// Older hosts (including upstream Linux hosts that turn one packet into one Ctrl+Shift+U sequence)
// do not, so clients keep sending one code point per packet to them.
static inline uint32_t utf8TextBatchVersionFromSdp(const char* sdp) {
    const char* name = "a=x-ss-utf8-text.batch:1";
    size_t nameLength = strlen(name);
    if (sdp == NULL) return 0;
    for (const char* line = sdp; line != NULL && *line; ) {
        if (strncmp(line, name, nameLength) == 0 &&
            (line[nameLength] == '\r' || line[nameLength] == '\n' || line[nameLength] == '\0')) return 1;
        line = strchr(line, '\n');
        if (line != NULL) ++line;
    }
    return 0;
}
