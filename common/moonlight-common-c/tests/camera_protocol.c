#undef NDEBUG
#include "CameraProtocol.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    assert(cameraVersionFromSdp(NULL) == 0);
    assert(cameraVersionFromSdp("v=0\r\na=x-ss-camera.version:1\r\n") == 1);
    const char* bad[] = {"a=x-ss-camera.version:2", "a=x-ss-camera.version:10",
        "a=x-ss-camera.version:1evil", "a=other:x-ss-camera.version:1", "a=x-ss-camera.version-other:1"};
    for (unsigned i = 0; i < sizeof(bad)/sizeof(bad[0]); ++i) assert(!cameraVersionFromSdp(bad[i]));
    unsigned char p[CAMERA_HEADER_SIZE + CAMERA_CHUNK_DATA] = {1,1,90};
    p[14] = 2;
    assert(validCameraChunk(p, sizeof(p)));
    assert(!validCameraChunk(p, sizeof(p)-1));
    p[12] = 1;
    assert(validCameraChunk(p, 25));
    p[12] = 2; assert(!validCameraChunk(p, 25));
    p[12] = 0; p[14] = 0; p[1] = 2;
    assert(validCameraChunk(p, 24));
    p[1] = 3; assert(!validCameraChunk(p, 24));
    p[1] = 2; p[4] = 1; assert(!validCameraChunk(p, 24));
    assert(!validCameraChunk(NULL, 24));
    assert(!validCameraChunk(p, 23));
    puts("Camera negotiation and framing passed");
    return 0;
}
