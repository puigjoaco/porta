// Real ENet sockets: local throttling must not starve rate-limited reverse audio.
#undef NDEBUG
#include "MicrophoneTransport.h"
#include <assert.h>
#include <stdio.h>

static unsigned pump(ENetHost* host) {
    ENetEvent event;
    unsigned received = 0;
    int status;
    while ((status = enet_host_service(host, &event, 0)) > 0) {
        if (event.type == ENET_EVENT_TYPE_RECEIVE) {
            assert(event.channelID == 6);
            assert(event.packet->flags & ENET_PACKET_FLAG_UNSEQUENCED);
            assert(!(event.packet->flags & ENET_PACKET_FLAG_RELIABLE));
            ++received;
            enet_packet_destroy(event.packet);
        }
    }
    assert(status >= 0);
    return received;
}

int main(void) {
    assert(enet_initialize() == 0);
    ENetAddress address = {0};
    assert(enet_address_set_host(&address, "127.0.0.1") == 0);
    ENetHost* server = enet_host_create(AF_INET, &address, 1, 8, 0, 0);
    assert(server != NULL);
    assert(enet_socket_get_address(server->socket, &address) == 0);
    ENetHost* client = enet_host_create(AF_INET, NULL, 1, 8, 0, 0);
    assert(client != NULL);
    ENetPeer* peer = enet_host_connect(client, &address, 8, 0);
    assert(peer != NULL);
    enet_uint32 begin = enet_time_get();
    while (peer->state != ENET_PEER_STATE_CONNECTED && enet_time_get() - begin < 2000) {
        pump(client);
        pump(server);
    }
    assert(peer->state == ENET_PEER_STATE_CONNECTED);
    pump(server);
    pump(client);

    for (unsigned fixed = 0; fixed < 2; ++fixed) {
        peer->packetThrottle = 0;
        peer->packetThrottleCounter = 0;
        if (fixed) {
            configureMicrophoneTransport(peer);
        }
        unsigned received = 0;
        for (unsigned i = 0; i < 320; ++i) {
            // RTT spikes would otherwise keep ENet's unreliable throttle at zero.
            peer->lastRoundTripTime = 10;
            peer->lastRoundTripTimeVariance = 1;
            enet_peer_throttle(peer, 100);
            unsigned char data = 1;
            ENetPacket* packet = enet_packet_create(&data, 1, ENET_PACKET_FLAG_UNSEQUENCED);
            assert(packet != NULL);
            assert(enet_peer_send(peer, 6, packet) == 0);
            enet_host_flush(client);
            received += pump(server);
            pump(client);
        }
        printf("mode=%s queued=320 received=%u throttle=%u nominal_max_gap_ms=%u\n",
               fixed ? "fixed" : "baseline", received, peer->packetThrottle, fixed ? 20 : 640);
        assert(received == (fixed ? 320 : 10));
    }
    enet_host_destroy(client);
    enet_host_destroy(server);
    enet_deinitialize();
    return 0;
}
