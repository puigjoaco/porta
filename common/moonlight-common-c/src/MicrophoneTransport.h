#pragma once
#include <enet/enet.h>

// Reverse Opus is already rate-limited to one small frame per 5 or 20 ms. ENet's
// RTT-based unreliable throttle can discard 31/32 frames on a healthy Wi-Fi
// link, starving voice for 640 ms. Keep delivery unreliable (no old speech
// retransmission), but disable that probabilistic deceleration for this peer.
// This must run under the ENet mutex or before the connection workers start.
static inline void configureMicrophoneTransport(ENetPeer* peer) {
    enet_peer_throttle_configure(peer, ENET_PEER_PACKET_THROTTLE_INTERVAL,
                                 ENET_PEER_PACKET_THROTTLE_SCALE, 0);
    peer->packetThrottle = ENET_PEER_PACKET_THROTTLE_SCALE;
}
